// SPDX-License-Identifier: Apache-2.0
#include "sources.h"
#include <stddefer.h>
#include "ascii.h"
#include "youtube/artist.h"
#include "youtube/formats.h"
#include "youtube/music.h"
#include "youtube/page.h"
#include "youtube/player-api.h"
#include "youtube/playlist.h"
#include "youtube/route.h"
#include "youtube/search.h"
#include "youtube/shared.h"
#include "embedded-json.h"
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
 for(size_t i = 0; i < continue_limit; ++i) free((void *)seen[i].data);
}
bool yt_saved_token(const strview *seen, size_t count, strview token) {
 for(size_t i = 0; i < count; ++i)
  if(text_equal(seen[i], token)) return true;
 return false;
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
 char url[64];
 snprintf(url, sizeof(url), "https://www.youtube.com/watch?hl=en&v=%.*s", (int)seed.size, seed.data);
 strview body = {};
 HttpReply *owner = nullptr;
 media_result status = sources_get(host, &(sources_http){.url = text_from(url)}, &body, &owner, error);
 if(status != result_ok) return status;
 yyjson_doc *player_doc = yt_extract_page(host, body, "ytInitialPlayerResponse");
 yyjson_doc *doc = yt_extract_page(host, body, "ytInitialData");
 reply_free(owner);
 yyjson_val *player_root = yyjson_doc_get_root(player_doc);
 yyjson_val *root = yyjson_doc_get_root(doc);
 defer {
  yyjson_doc_free(player_doc);
  yyjson_doc_free(doc);
 }
 if(sources_cancelled(host)) return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 if(!player_doc || !doc) return error_set(error, media_rejected, bad_media_err, "invalid recommendation response");
 if(!text_is(json_field(yyjson_obj_get(player_root, "playabilityStatus"), "status"), "OK"))
  return error_set(error, media_rejected, access_err, "youtube recommendation seed denied");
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
  if(section && !yyjson_is_arr(items)) return error_set(error, media_rejected, bad_media_err, "invalid recommendation section");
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
bool yt_capture_token(strview candidate, strview *token) {
 if(!candidate.size || candidate.size > 15000 || !yt_id_chars(candidate, true) || (token->data && !text_equal(candidate, *token))) return false;
 *token = candidate;
 return true;
}
static bool continuation_entries(yyjson_val *items, strview *token, const char *key, bool nested, bool radio) {
 for(size_t i = 0; i < yyjson_arr_size(items); ++i) {
  yyjson_val *entry = yyjson_arr_get(items, i);
  if(radio && !yyjson_is_obj(entry)) return false;
  if(nested) entry = yyjson_obj_get(entry, "continuation");
  yyjson_val *next = yyjson_obj_get(entry, key);
  if(next && !yt_capture_token(json_field(next, "continuation"), token)) return false;
 }
 return true;
}
bool yt_list_token(yyjson_val *list, strview *token, yt_token_kind kind) {
 const bool radio = kind == token_radio;
 if(radio) *token = (strview){};
 yyjson_val *items = yyjson_obj_get(list, "continuations");
 return !items || (yyjson_is_arr(items) && continuation_entries(items, token, radio ? "nextRadioContinuationData" : "nextContinuationData", false, radio) &&
                   (kind != token_album || continuation_entries(items, token, "reloadContinuationData", true, false)));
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
bool yt_browse_client(yyjson_doc *config, const char *name, char version[65], char country[3]) {
 yyjson_val *client = yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(config), "INNERTUBE_CONTEXT"), "client");
 strview v = json_field(client, "clientVersion"), gl = json_field(client, "gl");
 if(!text_is(json_field(client, "clientName"), name) || v.size < 3 || v.size > 64 || gl.size != 2 || gl.data[0] < 'A' || gl.data[0] > 'Z' || gl.data[1] < 'A' || gl.data[1] > 'Z')
  return false;
 unsigned dots = 0;
 bool digit = false;
 for(size_t i = 0; i < v.size; ++i) {
  char c = v.data[i];
  if(c == '.' && digit) {
   digit = false;
   ++dots;
  } else if(ascii_digit((unsigned char)c)) digit = true;
  else return false;
 }
 if(!digit || !dots || dots > 5) return false;
 text_copyz(version, v);
 memcpy(country, gl.data, 2);
 country[2] = 0;
 return true;
}
strview yt_trim(strview value) {
 while(value.size && script_space((unsigned char)value.data[0])) {
  ++value.data;
  --value.size;
 }
 while(value.size && script_space((unsigned char)value.data[value.size - 1])) --value.size;
 return value;
}
media_result sources_load(sources_host *host, strview id, media_error_view *error) {
 sources_route r;
 if(!route_parse(id, &r) || !r.valid) return error_set(error, media_unsupported, error_no_source, "unsupported youtube identifier");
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
 if(!label_valid(title, 1024) || !label_valid(author, 1024) || !duration || !yt_finite_renderer(details)) {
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
