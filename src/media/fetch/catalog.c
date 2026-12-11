// SPDX-License-Identifier: Apache-2.0
#include "text-pack.h"
#include "../../config/config.h"
#include "internal.h"
#include "metrics.h"
#include "catalog-http.h"
#include "catalog-state.h"
#include "hls.h"
#include "http-media.h"
#include "results.h"
#include "webcurl.h"
#include "../http/outbound-policy.h"
#include "../internal/cancel.h"
#include "../internal/media-input.h"
#include "clock.h"
#include "../internal/source-url.h"
#include "log/log.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
struct media_play_id {
 const sources_entry *source;
 strview identifier;
 bool live;
 char storage[];
};
struct media_reference {
 ref_view view;
 char *media_storage;
};
static bool capture_media(void *opaque, const ref_view *media) {
 media_reference *reference = opaque;
 reference->view = *media;
 strview *views[] = {&reference->view.url, &reference->view.mime_type, &reference->view.codec, &reference->view.rendition_id, &reference->view.source_name};
 return pack_text(&reference->media_storage, views, _Countof(views), true, false);
}
static media_result copy_source_error(media_error_view *out, const media_error_view *source, media_result status) {
 if(!out) return status;
 if(source->detail.data && source->detail.size) {
  *out = *source;
  return status;
 }
 uint32_t code = error_internal;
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
static media_result load_from_track(const trackref *track, media_load_result **out) {
 results_builder *builder = results_create(load_track);
 if(!results_add_track(builder, track)) {
  results_free(builder);
  return result_oom;
 }
 *out = builder;
 return result_ok;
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
 for(size_t i = 0; i < _Countof(catalog->resolves); ++i) {
  atomic_init(&catalog->resolves[i].ok, 0);
  atomic_init(&catalog->resolves[i].failed, 0);
 }
 for(size_t i = 0; i < cfg->source_count; ++i) {
  size_t j = 0;
  while(j < sources_len && !text_is(sources_entries[j].name, cfg->sources[i])) ++j;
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
resolve_tally resolve_counts(const media_catalog *catalog, size_t index) {
 return (resolve_tally){atomic_load_explicit(&catalog->resolves[index].ok, memory_order_relaxed), atomic_load_explicit(&catalog->resolves[index].failed, memory_order_relaxed)};
}
static void count_resolve(media_catalog *catalog, size_t index, media_result status) {
 atomic_uint_fast64_t *counter = status == result_ok ? &catalog->resolves[index].ok : &catalog->resolves[index].failed;
 atomic_fetch_add_explicit(counter, 1, memory_order_relaxed);
}
media_result catalog_load(media_catalog *catalog, const sources_entry *source, strview identifier, cancel_token *cancel, media_load_result **out, media_error_view *error) {
 *out = nullptr;
 *error = (media_error_view){};
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "catalog request cancelled");
 if(source) {
  media_error_view provider_error = {};
  const media_result status = sources_resolve(source, identifier, false, cancel, webcurl_now_ms() + 10000, out, &provider_error);
  const size_t index = (size_t)(source - sources_entries);
  count_resolve(catalog, index, status);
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
 count_resolve(catalog, sources_len, status);
 if(status == result_ok) {
  status = load_from_track(&track, out);
  if(status != result_ok) error_set(error, status, error_internal, "out of memory");
 }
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
 if(!source_id_valid(id.data, id.size)) return result_bad_arg;
 media_play_id *identity = malloc(sizeof(*identity) + id.size + 1U);
 if(!identity) return result_oom;
 identity->source = source;
 identity->live = live;
 identity->identifier = text_copyz(identity->storage, id);
 *out = identity;
 return result_ok;
}
static const sources_entry *enabled_source(const media_catalog *catalog, strview name) {
 for(size_t i = 0; i < sources_len; ++i)
  if(catalog->enabled[i] && text_equal(name, sources_entries[i].name)) return &sources_entries[i];
 return nullptr;
}
static media_result select_play(media_catalog *catalog, const trackref *track, cancel_token *cancel, media_play_id **out, media_error_view *error) {
 const sources_entry *source = enabled_source(catalog, track->source_name);
 if(!source) return error_set(error, media_unsupported, error_no_source, "playback source unavailable");
 if(source->playable) {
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
 if(!source_id_valid(query, size)) return error_set(error, result_bad_arg, bad_media_err, "invalid playback search query");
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
 if(!source_id_valid(track->source_name.data, track->source_name.size) || !source_id_valid(track->identifier.data, track->identifier.size) || !track_bounds(track) ||
    (track->has_source_range && track->position_ms == track->source_end_ms))
  return error_set(error, result_bad_arg, bad_media_err, "invalid playback track metadata");
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "playback selection cancelled");
 const bool http = text_is(track->source_name, "http");
 const bool live = track->stream && (http || text_is(track->source_name, "radio"));
 if(!http && !live) return select_play(catalog, track, cancel, out, error);
 if(live && (track->seekable || track->length_ms || track->position_ms || track->source_start_ms || track->source_end_ms))
  return error_set(error, result_bad_arg, bad_media_err, "live http tracks require unknown duration and no seek or range flags");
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
static iorc probe_size(media_input *input, cancel_token *cancel, uint64_t *size, bool *known, bool *started) {
 iorc status = in_begin_op(input, cancel, 0);
 *started = status == io_ok;
 if(*started) {
  status = media_input_size(input, size, known);
  in_end_op(input);
 }
 return status;
}
media_result catalog_resolve_play(const media_play_id *identity, uint32_t attempt, cancel_token *cancel, strview rendition, media_reference **out, media_error_view *error) {
 *out = nullptr;
 *error = (media_error_view){};
 if(rendition.size && !source_id_valid(rendition.data, rendition.size)) return error_set(error, result_bad_arg, bad_media_err, "invalid playback identity or rendition");
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "playback resolution cancelled");
 if(!identity->source) {
  const bool live = identity->live;
  if(rendition.size)
   return error_set(error, media_unsupported, error_no_source, live ? "live http rendition selection is not supported" : "http media rendition selection is not supported");
  media_input *input = nullptr;
  iorc open_status;
  if(live) {
   uint64_t now = 0;
   if(!mono_now_ns(&now) || now > UINT64_MAX - UINT64_C(8'000'000'000)) return error_set(error, op_failed, error_internal, "live media clock unavailable");
   open_status = hls_src_open(identity->identifier.data, identity->identifier.size, cancel, now + UINT64_C(8'000'000'000), &input);
  } else {
   open_status = http_source_open(identity->identifier.data, identity->identifier.size, false, 0, false, true, &input);
  }
  if(open_status != io_ok) return http_open_error(error, open_status, live ? "live http media could not be opened" : "direct http media could not be opened");
  uint64_t content_length = 0;
  bool length_known = false;
  if(!live) {
   bool started;
   const iorc io = probe_size(input, cancel, &content_length, &length_known, &started);
   if(io != io_ok) {
    input_release(input);
    return http_open_error(error, io, started ? "direct http media failed outbound validation or size discovery" : "direct http media operation could not start");
   }
  }
  if(cancel_wanted(cancel)) {
   input_release(input);
   return error_set(error, result_cancelled, error_cancelled, "playback resolution cancelled");
  }
  media_reference *reference = calloc(1, sizeof(*reference));
  if(!reference) {
   input_release(input);
   return error_oom(error);
  }
  if(live) {
   reference->view.flags = has_mime | media_has_codec;
   reference->view.mime_type = (strview){"audio/mpeg", sizeof("audio/mpeg") - 1u};
   reference->view.codec = (strview){"mp3", sizeof("mp3") - 1u};
  } else if(length_known) {
   reference->view.flags = media_has_len;
   reference->view.content_length = content_length;
  }
  reference->view.source_name = (strview){"http", sizeof("http") - 1u};
  reference->view.input = input;
  *out = reference;
  return result_ok;
 }
 media_reference *reference = calloc(1, sizeof(*reference));
 if(!reference) return error_oom(error);
 media_error_view provider_error = {};
 media_result status = resolve_media(identity->source, identity->identifier, attempt, rendition, cancel, webcurl_now_ms() + 10000, capture_media, reference, &provider_error);
 if(status != result_ok) {
  media_ref_release(reference);
  return copy_source_error(error, &provider_error, status);
 }
 const bool known = (reference->view.flags & media_has_len) != 0;
 const bool hls = (reference->view.flags & has_mime) != 0 && text_is(reference->view.mime_type, "application/vnd.apple.mpegurl");
 iorc io = hls ? hls_source_open(reference->view.url.data, reference->view.url.size, &reference->view.input)
               : http_source_open(reference->view.url.data, reference->view.url.size, known, reference->view.content_length, (reference->view.flags & 0x200U) != 0, true,
                                  &reference->view.input);
 if(io == io_ok && !known && !hls) {
  bool size_known = false, started;
  io = probe_size(reference->view.input, cancel, &reference->view.content_length, &size_known, &started);
  if(io == io_ok && size_known) reference->view.flags |= media_has_len;
 }
 const bool cancelled = cancel_wanted(cancel);
 if(io != io_ok || cancelled) {
  media_ref_release(reference);
  if(cancelled) return error_set(error, result_cancelled, error_cancelled, "playback resolution cancelled");
  return http_open_error(error, io, "plugin media could not be opened");
 }
 *out = reference;
 return result_ok;
}
void media_ref_release(media_reference *reference) {
 if(!reference) return;
 input_release(reference->view.input);
 free(reference->media_storage);
 free(reference);
}
const ref_view *reference_view(const media_reference *reference) { return &reference->view; }
