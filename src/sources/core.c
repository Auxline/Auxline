// SPDX-License-Identifier: Apache-2.0
#include "sources.h"
#include <stddefer.h>
#include "ascii.h"
#include "youtube/shared.h"
#include "youtube/music.h"
#include "youtube/player-api.h"
#include "youtube/route.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
bool yt_id_chars(strview id, bool token) {
 for(size_t i = 0; i < id.size; ++i) {
  const unsigned char c = (unsigned char)id.data[i];
  if(!ascii_alnum(c) && c != '_' && c != '-' && !(token && (c == '=' || c == '%' || c == '+' || c == '/'))) return false;
 }
 return true;
}
bool yt_video_id_ok(strview id) { return id.size == 11 && yt_id_chars(id, false); }
void yt_free_continues(strview seen[continue_limit]) {
 for(size_t i = 0; i < continue_limit; ++i) text_free(seen[i]);
}
bool yt_save_token(strview *slot, strview token) {
 char *copy = malloc(token.size);
 if(!copy) return false;
 memcpy(copy, token.data, token.size);
 *slot = (strview){copy, token.size};
 return true;
}
static bool walk_renderer(yyjson_val *node, const char *key, yyjson_val **found, size_t *budget, size_t depth) {
 if(*found) return true;
 if(!*budget || !depth) return false;
 --*budget;
 if(yyjson_is_obj(node)) {
  yyjson_val *candidate = yyjson_obj_get(node, key);
  if(candidate) {
   if(!yyjson_is_obj(candidate)) return false;
   *found = candidate;
   return true;
  }
  yyjson_obj_iter it = yyjson_obj_iter_with(node);
  yyjson_val *member;
  while((member = yyjson_obj_iter_next(&it)))
   if(!walk_renderer(yyjson_obj_iter_get_val(member), key, found, budget, depth - 1)) return false;
 } else if(yyjson_is_arr(node)) {
  yyjson_arr_iter it = yyjson_arr_iter_with(node);
  yyjson_val *child;
  while((child = yyjson_arr_iter_next(&it)))
   if(!walk_renderer(child, key, found, budget, depth - 1)) return false;
 }
 return true;
}
bool yt_find_renderer(yyjson_val *root, const char *key, size_t levels, yyjson_val **found) {
 size_t budget = 100'000;
 *found = nullptr;
 return !root || walk_renderer(root, key, found, &budget, levels);
}
media_result yt_add_unique(sources_host *host, const trackref *track, char seen[][11], size_t *count, media_error_view *error) {
 for(size_t i = 0; i < *count; ++i)
  if(!memcmp(seen[i], track->identifier.data, 11)) return result_ok;
 if(!results_add_track(host->builder, track)) return error_oom(error);
 memcpy(seen[(*count)++], track->identifier.data, 11);
 return result_ok;
}
static media_result related(sources_host *host, strview seed, media_error_view *error) {
 yyjson_doc *doc = nullptr;
 media_result status = yt_innertube(host, yt_web, "next", "videoId", seed, nullptr, (strview){}, &doc, error);
 if(status != result_ok) return status;
 defer yyjson_doc_free(doc);
 yyjson_val *root = yyjson_doc_get_root(doc);
 yyjson_val *watch = yyjson_obj_get(yyjson_obj_get(root, "contents"), "twoColumnWatchNextResults");
 yyjson_val *secondary = yyjson_obj_get(yyjson_obj_get(watch, "secondaryResults"), "secondaryResults");
 yyjson_val *results = yyjson_is_arr(secondary) ? secondary : yyjson_obj_get(secondary, "results");
 if(!yyjson_is_arr(results)) return error_set(error, media_rejected, bad_media_err, "invalid recommendation results");
 char seen[25][11];
 size_t found = 0;
 for(size_t i = 0; i < yyjson_arr_size(results) && found < _Countof(seen); ++i) {
  yyjson_val *entry = yyjson_arr_get(results, i);
  yyjson_val *section = yyjson_obj_get(entry, "itemSectionRenderer");
  yyjson_val *items = yyjson_obj_get(section, "contents");
  const size_t count = section ? yyjson_arr_size(items) : 1;
  for(size_t j = 0; j < count && found < _Countof(seen); ++j) {
   yyjson_val *item = section ? yyjson_arr_get(items, j) : entry;
   trackref track;
   char title[1024], author[1024], uri[64];
   if(!yt_video_renderer(yyjson_obj_get(item, "compactVideoRenderer"), &track, title, author, uri) &&
      !yt_lockup_renderer(yyjson_obj_get(item, "lockupViewModel"), &track, author, uri))
    continue;
   if(text_equal(track.identifier, seed)) continue;
   status = yt_add_unique(host, &track, seen, &found, error);
   if(status != result_ok) return status;
  }
 }
 return found ? result_ok : error_set(error, media_unsupported, error_no_matches, "no supported recommendations");
}
void yt_capture_token(strview candidate, strview *token) {
 if(!token->size && candidate.size) *token = candidate;
}
static void continuation_entries(yyjson_val *items, strview *token, const char *key, bool nested) {
 for(size_t i = 0; i < yyjson_arr_size(items); ++i) {
  yyjson_val *entry = yyjson_arr_get(items, i);
  if(nested) entry = yyjson_obj_get(entry, "continuation");
  yt_capture_token(json_field(yyjson_obj_get(entry, key), "continuation"), token);
 }
}
void yt_list_token(yyjson_val *list, strview *token, yt_token_kind kind) {
 const bool radio = kind == token_radio;
 if(radio) *token = (strview){};
 yyjson_val *items = yyjson_obj_get(list, "continuations");
 continuation_entries(items, token, radio ? "nextRadioContinuationData" : "nextContinuationData", false);
 if(kind == token_album) continuation_entries(items, token, "reloadContinuationData", true);
}
strview yt_bullet(strview *rest) {
 strview part = *rest;
 const char *mark = part.size >= 3 ? memmem(part.data, part.size, "\xe2\x80\xa2", 3) : nullptr;
 if(mark) {
  part.size = (size_t)(mark - part.data);
  *rest = (strview){mark + 3, rest->size - part.size - 3};
 } else *rest = (strview){};
 return yt_trim(part);
}
static bool script_space(unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }
strview yt_trim(strview value) {
 while(value.size && script_space((unsigned char)value.data[0])) {
  ++value.data;
  --value.size;
 }
 while(value.size && script_space((unsigned char)value.data[value.size - 1])) --value.size;
 return value;
}
media_result sources_load(sources_host *host, strview id, bool search, media_error_view *error) {
 sources_route r = {.type = load_search, .query = id, .music = true, .valid = true};
 if(!search && !route_parse(id, &r)) return error_set(error, media_unsupported, error_no_source, "unsupported identifier");
 if(!r.valid) return error_set(error, media_unsupported, error_no_source, "unsupported youtube identifier");
 host->builder = results_create(r.type);
 if(!host->builder) return error_oom(error);
 if(r.artist) return yt_artist_load(host, r.artist_id, r.radio, error);
 if(r.related) return r.music ? yt_music_related(host, r.video, error) : related(host, r.video, error);
 if(r.type == load_search) {
  char decoded[512];
  if(r.encoded_query && !route_decode_param(r.query, decoded, sizeof(decoded), &r.query)) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube request");
  return r.music ? yt_music_search(host, yt_trim(r.query), error) : yt_search(host, yt_trim(r.query), error);
 }
 if(r.type == load_playlist) return r.album ? yt_music_album(host, r.list, error) : yt_playlist(host, r.list, r.video, r.has_position, r.position, error);
 id = r.video;
 char uri[64];
 snprintf(uri, sizeof(uri), "https://www.youtube.com/watch?v=%.*s", (int)id.size, id.data);
 yyjson_doc *doc = nullptr;
 media_result status = yt_player_request(host, id, &doc, error);
 if(status != result_ok) return status;
 yyjson_val *root = yyjson_doc_get_root(doc);
 yyjson_val *details = yyjson_obj_get(root, "videoDetails");
 const strview title = json_field(details, "title"), author = json_field(details, "author");
 const int64_t duration = yt_seconds_ms(json_field(details, "lengthSeconds"));
 if(!title.size || !author.size || !duration || !yt_finite_renderer(details)) {
  status = error_set(error, media_unsupported, error_no_source, "unsupported youtube video metadata");
 } else if(r.has_position && r.position >= duration) {
  status = error_set(error, media_rejected, bad_media_err, "youtube start timestamp is outside the track");
 } else {
  trackref track = {.source_name = text_from("youtube"),
                    .identifier = id,
                    .title = title,
                    .author = author,
                    .uri = text_from(uri),
                    .length_ms = duration,
                    .position_ms = r.position,
                    .seekable = true};
  trackopt options[32];
  track.audio_track_count = yt_audio_options(root, options);
  if(track.audio_track_count) track.audio_tracks = options;
  track.artwork_url = yt_thumbnail(yyjson_obj_get(details, "thumbnail"));
  if(track.artwork_url.size) track.has_artwork_url = true;
  if(sources_cancelled(host)) status = error_set(error, result_cancelled, error_cancelled, "sources cancelled");
  else if(!results_add_track(host->builder, &track)) status = error_oom(error);
 }
 yyjson_doc_free(doc);
 return status;
}
