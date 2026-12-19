// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "../../config/config.h"
#include "metrics.h"
#include "catalog-http.h"
#include "catalog-state.h"
#include "hls.h"
#include "http-media.h"
#include "results.h"
#include "webcurl.h"
#include "../http/outbound-policy.h"
#include "../internal/media-input.h"
#include "clock.h"
#include "log/log.h"
#include <stdlib.h>
#include <string.h>
struct media_play_id {
 const sources_entry *source;
 strview identifier;
 bool live;
 char storage[];
};
static media_result copy_source_error(media_error_view *out, const media_error_view *source, media_result status) {
 if(source->detail.data && source->detail.size) {
  *out = *source;
  return status;
 }
 media_error_code code = error_internal;
 const char *detail = "catalog provider request failed";
 if(status == result_cancelled) {
  code = error_cancelled;
  detail = "catalog request cancelled";
 } else if(status == result_timeout) {
  code = error_timeout;
  detail = "catalog request timed out";
 } else if(status == media_unsupported) {
  code = error_no_source;
  detail = "catalog source is not supported";
 }
 return error_set(out, status, code, detail);
}
static const sources_entry *catalog_match_src(strview identifier) {
 outbound_url url = {};
 const char *fragment = memchr(identifier.data, '#', identifier.size);
 const size_t url_size = fragment ? (size_t)(fragment - identifier.data) : identifier.size;
 const bool has_url = out_parse_url(identifier.data, url_size, &url);
 for(size_t i = 0; i < sources_len; ++i) {
  const sources_entry *source = &sources_entries[i];
  for(size_t j = 0; j < _Countof(source->prefixes) && source->prefixes[j]; ++j)
   if(text_starts(identifier, source->prefixes[j])) return source;
  if(has_url && source_domain(source, (strview){url.host, url.host_length})) return source;
 }
 return nullptr;
}
media_result catalog_create(const config *cfg, media_catalog **out) {
 *out = nullptr;
 media_catalog *catalog = calloc(1, sizeof(*catalog));
 if(!catalog) return result_oom;
 for(size_t i = 0; i < cfg->source_count; ++i) {
  const size_t j = source_index(text_from(cfg->sources[i]));
  if(j == sources_len) {
   free(catalog);
   return result_bad_arg;
  }
  catalog->enabled[j] = true;
 }
 const media_result status = sources_initialize(cfg);
 if(status != result_ok) {
  free(catalog);
  return status;
 }
 *out = catalog;
 return result_ok;
}
size_t catalog_names(const media_catalog *catalog, strview *names) {
 names[0] = text_from("http");
 size_t count = 1;
 for(size_t i = 0; i < sources_len; ++i)
  if(catalog->enabled[i]) names[count++] = sources_entries[i].name;
 return count;
}
media_result catalog_load(const sources_entry *source, strview identifier, cancel_token *cancel, media_load_result **out, media_error_view *error) {
 *out = nullptr;
 *error = (media_error_view){};
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "catalog request cancelled");
 if(source) {
  media_error_view provider_error = {};
  const media_result status = sources_resolve(source, identifier, false, cancel, webcurl_now_ms() + 10000, out, &provider_error);
  const size_t index = (size_t)(source - sources_entries);
  metric_resolved(index, status);
  if(status != result_ok) {
   copy_source_error(error, &provider_error, status);
   metric_load(index, status, load_empty, error->code);
   return status;
  }
  load_result_view view = {};
  results_view(*out, &view);
  metric_load(index, status, view.type, 0);
  return status;
 }
 trackref track;
 media_result status = http_load_track(identifier, cancel, &track, error);
 metric_resolved(sources_len, status);
 if(status == result_ok) status = results_single(out, &track, error);
 metric_load(sources_len, status, load_track, error->code);
 return status;
}
media_result catalog_match(const media_catalog *catalog, strview identifier, const sources_entry **out) {
 const sources_entry *source = catalog_match_src(identifier);
 *out = source;
 if(source) return catalog->enabled[source - sources_entries] ? result_ok : media_unsupported;
 return http_scheme(identifier) ? result_ok : media_unsupported;
}
static media_result make_identity(const sources_entry *source, strview id, bool live, media_play_id **out) {
 media_play_id *identity = malloc(sizeof(*identity) + id.size + 1U);
 if(!identity) return result_oom;
 identity->source = source;
 identity->live = live;
 identity->identifier = text_copyz(identity->storage, id);
 *out = identity;
 return result_ok;
}
static const sources_entry *enabled_source(const media_catalog *catalog, strview name) {
 const size_t index = source_index(name);
 return index < sources_len && catalog->enabled[index] ? &sources_entries[index] : nullptr;
}
static media_result select_play(media_catalog *catalog, const trackref *track, cancel_token *cancel, media_play_id **out, media_error_view *error) {
 const sources_entry *source = enabled_source(catalog, track->source_name);
 if(!source) return error_set(error, media_unsupported, error_no_source, "playback source unavailable");
 if(source->media) {
  if(track->has_source_range) return error_set(error, result_bad_arg, bad_media_err, "unsupported source track bounds");
  return make_identity(source, track->identifier, false, out);
 }
 source = enabled_source(catalog, (strview){"youtube", sizeof("youtube") - 1u});
 if(!source || track->has_source_range) return error_set(error, media_unsupported, error_no_source, "youtube playback resolver unavailable");
 const bool author = track->author.size && !text_is(track->author, "unknown artist");
 if(!track->title.size || track->title.size > 512 || (author && track->author.size >= 512u - track->title.size))
  return error_set(error, result_bad_arg, bad_media_err, "invalid playback search query");
 char query[513];
 size_t size = 0;
 if(author) {
  memcpy(query, track->author.data, track->author.size);
  size = track->author.size;
  query[size++] = ' ';
 }
 memcpy(query + size, track->title.data, track->title.size);
 size += track->title.size;
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "playback selection cancelled");
 results_builder *builder = nullptr;
 media_error_view source_error = {};
 const int64_t started = webcurl_now_ms();
 const char *name = text_is(track->source_name, "applemusic")    ? "apple"
                    : text_is(track->source_name, "amazonmusic") ? "amazon"
                      : text_is(track->source_name, "deezer")    ? "deezer"
                                                                 : "spotify";
 media_result status = sources_resolve(source, (strview){query, size}, true, cancel, started + 20000, &builder, &source_error);
 if(status != result_ok) {
  log_line(log_debug, name, "failed · %.*s · %s", (int)source_error.detail.size, source_error.detail.data, log_ms(webcurl_now_ms() - started).text);
  return copy_source_error(error, &source_error, status);
 }
 load_result_view matches;
 results_view(builder, &matches);
 const trackref *match = catalog_best_match(track, &matches);
 if(match) log_line(log_debug, name, "match · %.*s · %s", (int)match->identifier.size, match->identifier.data, log_ms(webcurl_now_ms() - started).text);
 else log_line(log_debug, name, "no match · %s", log_ms(webcurl_now_ms() - started).text);
 if(cancel_wanted(cancel)) status = error_set(error, result_cancelled, error_cancelled, "playback selection cancelled");
 else if(match && text_equal(match->source_name, source->name)) status = make_identity(source, match->identifier, false, out);
 else status = error_set(error, op_failed, error_no_matches, "no playable youtube catalog match");
 results_free(builder);
 return status;
}
media_result catalog_select_play(media_catalog *catalog, const trackref *track, cancel_token *cancel, media_play_id **out, media_error_view *error) {
 *out = nullptr;
 *error = (media_error_view){};
 if(track->has_source_range && track->position_ms == track->source_end_ms) return error_set(error, result_bad_arg, bad_media_err, "invalid playback track metadata");
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "playback selection cancelled");
 const bool http = text_is(track->source_name, "http");
 const bool live = track->stream && (http || text_is(track->source_name, "radio"));
 if(!http && !live) return select_play(catalog, track, cancel, out, error);
 const strview url = live && track->uri.size ? track->uri : track->identifier;
 if(!http_id_valid(url)) return error_set(error, result_bad_arg, bad_media_err, live ? "live http tracks require a valid http url" : "invalid direct http media identifier");
 const media_result status = make_identity(nullptr, url, live, out);
 if(status != result_ok || !*out) return error_set(error, status == result_ok ? internal_error : status, error_internal, "out of memory");
 if(cancel_wanted(cancel)) {
  free(*out);
  *out = nullptr;
  return error_set(error, result_cancelled, error_cancelled, "playback selection cancelled");
 }
 return result_ok;
}
media_result catalog_resolve_play(const media_play_id *identity, uint32_t attempt, cancel_token *cancel, strview rendition, media_reference *out, media_error_view *error) {
 *out = (media_reference){};
 *error = (media_error_view){};
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "playback resolution cancelled");
 ref_view media = {};
 defer if(identity->source) text_free(media.url);
 if(identity->source) {
  media_error_view provider_error = {};
  const media_result status = resolve_media(identity->source, identity->identifier, attempt, rendition, cancel, webcurl_now_ms() + 10000, &media, &provider_error);
  if(status != result_ok) return copy_source_error(error, &provider_error, status);
 } else {
  if(rendition.size)
   return error_set(error, media_unsupported, error_no_source,
                    identity->live ? "live http rendition selection is not supported" : "http media rendition selection is not supported");
  media.url = identity->identifier;
 }
 media_input *input = nullptr;
 defer input_release(input);
 iorc io;
 const char *detail = "direct http media could not be opened";
 if(identity->live) {
  io = http_stream_open(media.url.data, media.url.size, cancel, mono_now_ns() + UINT64_C(8'000'000'000), &input);
  detail = "live http media could not be opened";
 } else if(media.hls) {
  io = hls_source_open(media.url.data, media.url.size, &input);
 } else {
  io = http_source_open(media.url, media.content_length, media.immutable, true, &input);
  if(io == io_ok && !media.content_length) {
   detail = "direct http media operation could not start";
   io = in_begin_op(input, cancel, 0);
   if(io == io_ok) {
    detail = "direct http media failed outbound validation or size discovery";
    io = media_input_size(input, &media.content_length);
    in_end_op(input);
   }
  }
 }
 if(!identity->source && io != io_ok) return http_open_error(error, io, detail);
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "playback resolution cancelled");
 if(io != io_ok) return http_open_error(error, io, "source media could not be opened");
 *out = (media_reference){.input = input, .content_length = media.content_length};
 input = nullptr;
 return result_ok;
}
