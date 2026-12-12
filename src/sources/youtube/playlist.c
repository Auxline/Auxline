// SPDX-License-Identifier: Apache-2.0
#include "playlist.h"
#include <stddefer.h>
#include "page.h"
#include "shared.h"
#include "catalog-limits.h"
#include "embedded-json.h"
#include <stdio.h>
#include <stdlib.h>
bool yt_playlist_id_ok(strview id) { return id.size >= 3 && id.size <= 128 && yt_id_chars(id, false); }
bool yt_mix_id(strview id) { return text_starts(id, "RD") && !text_starts(id, "RDCL"); }
typedef struct playlist_progress {
 sources_host *host;
 strview seed;
 int64_t position;
 bool has_position, mix;
 size_t count;
 uint64_t duration;
 int32_t selected;
 bool partial;
 char ids[collection_cap][11];
 char entry_ids[collection_cap][256];
 size_t entry_sizes[collection_cap];
} playlist_progress;
static bool continue_command(yyjson_val *command, strview *token) {
 if(!command) return true;
 yyjson_val *metadata = yyjson_obj_get(yyjson_obj_get(command, "commandMetadata"), "webCommandMetadata");
 if(!text_is(json_field(metadata, "apiUrl"), "/youtubei/v1/browse") || !yyjson_is_true(yyjson_obj_get(metadata, "sendPost"))) return true;
 return yt_capture_token(json_field(yyjson_obj_get(command, "continuationCommand"), "token"), token);
}
static bool continue_item(yyjson_val *entry, strview *token) {
 yyjson_val *item = yyjson_obj_get(entry, "continuationItemViewModel");
 if(item) return continue_command(yyjson_obj_get(yyjson_obj_get(item, "continuationCommand"), "innertubeCommand"), token);
 item = yyjson_obj_get(entry, "continuationItemRenderer");
 if(!item) return true;
 yyjson_val *commands[] = {yyjson_obj_get(item, "continuationEndpoint"), yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(item, "button"), "buttonRenderer"), "command")};
 for(size_t i = 0; i < _Countof(commands); ++i) {
  if(!continue_command(commands[i], token)) return false;
  yyjson_val *nested = yyjson_obj_get(yyjson_obj_get(commands[i], "commandExecutorCommand"), "commands");
  for(size_t j = 0; j < yyjson_arr_size(nested); ++j)
   if(!continue_command(yyjson_arr_get(nested, j), token)) return false;
 }
 return true;
}
static media_result playlist_entry(playlist_progress *progress, yyjson_val *entry, strview *token, media_error_view *error) {
 sources_host *host = progress->host;
 if(sources_cancelled(host)) return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 if(progress->count == collection_max) {
  progress->partial = true;
  return result_ok;
 }
 if(yyjson_obj_get(entry, "continuationItemRenderer") || yyjson_obj_get(entry, "continuationItemViewModel"))
  return continue_item(entry, token) ? result_ok : error_bad_media(error, "ambiguous youtube continuation");
 trackref track;
 char title[1024], author[1024], uri[64];
 yyjson_val *node = yyjson_obj_get(entry, progress->mix ? "playlistPanelVideoRenderer" : "playlistVideoRenderer");
 if(!yt_video_renderer(node, &track, title, author, uri)) {
  node = yyjson_obj_get(entry, "lockupViewModel");
  if(progress->mix || !yt_lockup_renderer(node, &track, author, uri)) {
   progress->partial = true;
   return result_ok;
  }
 }
 strview key = progress->mix ? (strview){} : json_field(node, "setVideoId");
 if(key.size > 256) key = (strview){};
 for(size_t j = 0; j < progress->count; ++j) {
  if(key.size != progress->entry_sizes[j]) continue;
  if(key.size && memcmp(progress->entry_ids[j], key.data, key.size)) continue;
  if(!key.size && memcmp(progress->ids[j], track.identifier.data, 11)) continue;
  if(memcmp(progress->ids[j], track.identifier.data, 11)) return error_bad_media(error, "conflicting playlist entry identity");
  return result_ok;
 }
 if(progress->selected < 0 && text_equal(progress->seed, track.identifier)) {
  if(progress->has_position) {
   if(progress->position >= track.length_ms) return error_bad_media(error, "youtube start timestamp is outside the track");
   track.position_ms = progress->position;
  }
  progress->selected = (int32_t)progress->count;
 }
 if(!results_add_track(host->builder, &track)) return error_oom(error);
 memcpy(progress->ids[progress->count], track.identifier.data, 11);
 if(key.size) memcpy(progress->entry_ids[progress->count], key.data, key.size);
 progress->entry_sizes[progress->count] = key.size;
 ++progress->count;
 progress->duration += (uint64_t)track.length_ms;
 return result_ok;
}
static media_result playlist_entries(playlist_progress *progress, yyjson_val *entries, strview *token, media_error_view *error) {
 if(!yyjson_is_arr(entries)) return error_bad_media(error, "invalid youtube response");
 for(size_t i = 0; i < yyjson_arr_size(entries); ++i) {
  media_result status = playlist_entry(progress, yyjson_arr_get(entries, i), token, error);
  if(status != result_ok) return status;
 }
 return result_ok;
}
static bool continue_target(strview target, strview id) {
 if(!target.data || text_equal(target, id) || text_is(target, "playlist-video-list")) return true;
 static const char *const prefixes[] = {"VL", "browse-feedVL"};
 for(size_t i = 0; i < _Countof(prefixes); ++i) {
  size_t n = strlen(prefixes[i]);
  if(target.size == n + id.size && !memcmp(target.data, prefixes[i], n) && !memcmp(target.data + n, id.data, id.size)) return true;
 }
 return false;
}
static media_result continue_entries(playlist_progress *progress, yyjson_val *root, strview id, strview *token, media_error_view *error) {
 if(!yyjson_is_obj(root) || yyjson_obj_get(root, "error")) goto invalid;
 static const char *const envelopes[] = {"onResponseReceivedActions", "onResponseReceivedEndpoints", "onResponseReceivedCommands"};
 bool matched = false;
 for(size_t i = 0; i < _Countof(envelopes); ++i) {
  yyjson_val *env = yyjson_obj_get(root, envelopes[i]);
  if(!env) continue;
  if(!yyjson_is_arr(env)) goto invalid;
  for(size_t j = 0; j < yyjson_arr_size(env); ++j) {
   yyjson_val *action = yyjson_obj_get(yyjson_arr_get(env, j), "appendContinuationItemsAction");
   if(!action || !continue_target(json_field(action, "targetId"), id)) continue;
   yyjson_val *items = yyjson_obj_get(action, "continuationItems");
   if(!yyjson_is_arr(items)) goto invalid;
   matched = true;
   for(size_t k = 0; k < yyjson_arr_size(items); ++k) {
    yyjson_val *entry = yyjson_arr_get(items, k), *section = yyjson_obj_get(entry, "itemSectionRenderer");
    if(section) {
     if(!text_equal(json_field(section, "targetId"), id)) continue;
     media_result status = playlist_entries(progress, yyjson_obj_get(section, "contents"), token, error);
     if(status != result_ok) return status;
    } else if(yyjson_obj_get(entry, "playlistVideoRenderer") || yyjson_obj_get(entry, "lockupViewModel")) {
     media_result status = playlist_entry(progress, entry, token, error);
     if(status != result_ok) return status;
    } else if(!continue_item(entry, token)) goto invalid;
   }
  }
  if(matched) return result_ok;
 }
 yyjson_val *legacy = yyjson_obj_get(yyjson_obj_get(root, "continuationContents"), "playlistVideoListContinuation");
 if(legacy && yt_identity_matches(legacy, "playlistId", id) && yt_legacy_token(legacy, token)) return playlist_entries(progress, yyjson_obj_get(legacy, "contents"), token, error);
invalid:
 return error_bad_media(error, "invalid youtube response");
}
static media_result browse_next(sources_host *host, const char *version, const char *country, strview token, yyjson_doc **out, media_error_view *error) {
 *out = nullptr;
 char *payload = malloc(16384);
 if(!payload) return error_oom(error);
 int n = snprintf(payload, 16384,
                  "{\"context\":{\"client\":{\"clientName\":\"WEB\",\"clientVersion\":\"%s\","
                  "\"hl\":\"en\",\"gl\":\"%s\"}},\"continuation\":\"%.*s\"}",
                  version, country, (int)token.size, token.data);
 if(n < 0 || (size_t)n >= 16384) {
  free(payload);
  return error_bad_media(error, "youtube continuation too large");
 }
 const strview headers[] = {text_from("Content-Type: application/json"), text_from("Accept-Language: en-US,en;q=0.9")};
 sources_http request = {
 .url = text_from("https://www.youtube.com/youtubei/v1/browse?prettyPrint=false"), .body = {payload, (size_t)n}, .headers = headers, .header_count = _Countof(headers)};
 strview body = {};
 HttpReply *owner = nullptr;
 media_result status = sources_get(host, &request, &body, &owner, error);
 free(payload);
 if(status != result_ok) return status;
 if(sources_cancelled(host)) {
  reply_free(owner);
  return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 }
 *out = read_object(body);
 reply_free(owner);
 return *out ? result_ok : error_bad_media(error, "invalid youtube response");
}
media_result yt_playlist(sources_host *host, strview id, strview seed, bool has_position, int64_t position, media_error_view *error) {
 if(!yt_playlist_id_ok(id)) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube request");
 const bool mix = yt_mix_id(id);
 if(mix && !yt_video_id_ok(seed)) return error_set(error, result_bad_arg, bad_media_err, "youtube mix requires a video");
 char uri[192], url[192];
 int n = mix ? snprintf(uri, sizeof(uri), "https://www.youtube.com/watch?v=%.*s&list=%.*s", (int)seed.size, seed.data, (int)id.size, id.data)
             : snprintf(uri, sizeof(uri), "https://www.youtube.com/playlist?list=%.*s", (int)id.size, id.data);
 int m = mix ? snprintf(url, sizeof(url), "https://www.youtube.com/watch?hl=en&v=%.*s&list=%.*s", (int)seed.size, seed.data, (int)id.size, id.data)
             : snprintf(url, sizeof(url), "https://www.youtube.com/playlist?hl=en&list=%.*s", (int)id.size, id.data);
 if(n < 0 || (size_t)n >= sizeof(uri) || m < 0 || (size_t)m >= sizeof(url)) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube request");
 strview body = {};
 HttpReply *owner = nullptr;
 media_result status = sources_get(host, &(sources_http){.url = text_from(url)}, &body, &owner, error);
 if(status != result_ok) return status;
 yyjson_doc *doc = yt_extract_page(host, body, "ytInitialData");
 yyjson_doc *config = doc && !mix ? yt_extract_page(host, body, "ytcfg.set(") : nullptr;
 char version[65], country[3];
 const bool have_client = config && yt_browse_client(config, "WEB", version, country);
 yyjson_doc_free(config);
 reply_free(owner);
 if(sources_cancelled(host)) {
  yyjson_doc_free(doc);
  return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 }
 if(!doc) return error_bad_media(error, "youtube playlist data unavailable");
 yyjson_val *root = yyjson_doc_get_root(doc);
 yyjson_val *metadata = yyjson_obj_get(yyjson_obj_get(root, "metadata"), "playlistMetadataRenderer");
 yyjson_val *header = yyjson_obj_get(yyjson_obj_get(root, "header"), "playlistHeaderRenderer");
 yyjson_val *contents = yyjson_obj_get(root, "contents");
 strview token = {}, outer_token = {}, mix_name = {};
 char name_buffer[1024];
 strview seen[continue_limit] = {};
 playlist_progress *progress = nullptr;
 yyjson_val *entries = nullptr;
 defer {
  yt_free_continues(seen);
  free(progress);
  yyjson_doc_free(doc);
 }
 if(!yt_identity_matches(metadata, "playlistId", id) || !yt_identity_matches(header, "playlistId", id)) goto invalid;
 if(mix) {
  if(!yt_endpoint_matches(yyjson_obj_get(root, "currentVideoEndpoint"), seed)) goto invalid;
  yyjson_val *watch = yyjson_obj_get(contents, "twoColumnWatchNextResults");
  yyjson_val *panel = yyjson_obj_get(yyjson_obj_get(watch, "playlist"), "playlist");
  if(!text_equal(json_field(panel, "playlistId"), id)) goto invalid;
  entries = yyjson_obj_get(panel, "contents");
  mix_name = json_field(panel, "title");
  if(!label_valid(mix_name, 1024)) mix_name = yt_render_text(yyjson_obj_get(panel, "title"), name_buffer);
 } else {
  yyjson_val *tabs = yyjson_obj_get(yyjson_obj_get(contents, "twoColumnBrowseResultsRenderer"), "tabs");
  yyjson_val *selected = nullptr;
  if(!yyjson_is_arr(tabs)) goto invalid;
  for(size_t i = 0; i < yyjson_arr_size(tabs); ++i) {
   yyjson_val *tab = yyjson_obj_get(yyjson_arr_get(tabs, i), "tabRenderer");
   if(yyjson_is_true(yyjson_obj_get(tab, "selected"))) {
    if(selected) goto invalid;
    selected = yyjson_obj_get(tab, "content");
   }
  }
  if(!yyjson_is_obj(selected)) goto invalid;
  yyjson_val *list = nullptr;
  if(!yt_find_renderer(selected, "playlistVideoListRenderer", SIZE_MAX, &list)) goto invalid;
  if(list) {
   if(!yt_identity_matches(list, "playlistId", id)) goto invalid;
   entries = yyjson_obj_get(list, "contents");
   if(!yt_legacy_token(list, &token)) goto invalid;
  } else {
   yyjson_val *sections = yyjson_obj_get(yyjson_obj_get(selected, "sectionListRenderer"), "contents");
   if(!yyjson_is_arr(sections)) goto invalid;
   for(size_t i = 0; i < yyjson_arr_size(sections); ++i) {
    yyjson_val *section = yyjson_arr_get(sections, i);
    yyjson_val *item = yyjson_obj_get(section, "itemSectionRenderer");
    if(text_equal(json_field(item, "targetId"), id)) {
     if(entries) goto invalid;
     entries = yyjson_obj_get(item, "contents");
    }
    if(entries && !outer_token.data && i > 0 && text_equal(json_field(yyjson_obj_get(yyjson_arr_get(sections, i - 1U), "itemSectionRenderer"), "targetId"), id) &&
       !continue_item(section, &outer_token))
     goto invalid;
   }
  }
 }
 if(!yyjson_is_arr(entries)) goto invalid;
 progress = calloc(1, sizeof(*progress));
 if(!progress) return error_oom(error);
 progress->host = host;
 progress->mix = mix;
 progress->seed = seed;
 progress->has_position = has_position;
 progress->position = position;
 progress->selected = -1;
 status = playlist_entries(progress, entries, &token, error);
 if(status != result_ok) return status;
 if(!token.data) token = outer_token;
 strview name = label_valid(mix_name, 1024) ? mix_name : json_field(metadata, "title");
 char author_buffer[1024];
 if(!label_valid(name, 1024)) name = yt_render_text(yyjson_obj_get(header, "title"), name_buffer);
 const strview fallback_name = text_from("youtube playlist");
 if(!label_valid(name, 1024)) name = fallback_name;
 strview author = yt_render_text(yyjson_obj_get(header, "ownerText"), author_buffer);
 if(!label_valid(author, 1024)) author = json_field(metadata, "ownerName");
 if(!label_valid(author, 1024)) author = (strview){};
 const bool will_continue = token.size && progress->count < collection_max && have_client;
 if(will_continue) {
  if(name.data != name_buffer) {
   memcpy(name_buffer, name.data, name.size);
   name.data = name_buffer;
  }
  if(author.size && author.data != author_buffer) {
   memcpy(author_buffer, author.data, author.size);
   author.data = author_buffer;
  }
 }
 for(size_t page = 0; token.size && progress->count < collection_max && page < continue_limit && have_client; ++page) {
  if(!yt_save_token(&seen[page], token)) return error_oom(error);
  yyjson_doc_free(doc);
  status = browse_next(host, version, country, seen[page], &doc, error);
  if(status != result_ok) return status;
  strview following = {};
  status = continue_entries(progress, yyjson_doc_get_root(doc), id, &following, error);
  if(status == result_ok && following.size && yt_saved_token(seen, page + 1, following)) status = error_bad_media(error, "repeated youtube continuation");
  token = following;
  if(status != result_ok) return status;
 }
 if(sources_cancelled(host)) return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 if(!progress->count) return error_set(error, media_unsupported, error_no_matches, "no available youtube playlist tracks");
 if(has_position && progress->selected < 0) return error_set(error, media_unsupported, error_no_matches, "timestamped video is not in the loaded playlist");
 progress->partial |= token.size != 0;
 collection_view collection = {.kind = mix ? collection_mix : collection_playlist,
                               .flags = collection_has_kind | collection_has_id | collection_has_uri | collection_duration,
                               .identifier = id,
                               .uri = text_from(uri),
                               .source_name = text_from("youtube"),
                               .known_dur_ms = progress->duration,
                               .loaded_tracks = progress->count};
 if(author.size) {
  collection.author = author;
  collection.flags |= collection_has_author;
 }
 if(will_continue || ((name.data == name_buffer || name.data == fallback_name.data) && (!author.size || author.data == author_buffer))) {
  yyjson_doc_free(doc);
  doc = nullptr;
 }
 if(!sources_collection(host, progress->selected, name, &collection, progress->partial)) status = error_oom(error);
 return status;
invalid:
 return error_bad_media(error, "invalid youtube response");
}
