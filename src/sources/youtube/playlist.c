// SPDX-License-Identifier: Apache-2.0
#include "shared.h"
#include <stddefer.h>
#include "catalog-limits.h"
#include <stdio.h>
#include <stdlib.h>
bool yt_playlist_id_ok(strview id) { return id.size >= 3 && yt_id_chars(id, false); }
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
static void continue_command(yyjson_val *command, strview *token) {
 yyjson_val *metadata = yyjson_obj_get(yyjson_obj_get(command, "commandMetadata"), "webCommandMetadata");
 if(text_is(json_field(metadata, "apiUrl"), "/youtubei/v1/browse") && yyjson_is_true(yyjson_obj_get(metadata, "sendPost")))
  yt_capture_token(json_field(yyjson_obj_get(command, "continuationCommand"), "token"), token);
}
static void continue_item(yyjson_val *entry, strview *token) {
 yyjson_val *item = yyjson_obj_get(entry, "continuationItemViewModel");
 if(item) {
  continue_command(yyjson_obj_get(yyjson_obj_get(item, "continuationCommand"), "innertubeCommand"), token);
  return;
 }
 item = yyjson_obj_get(entry, "continuationItemRenderer");
 yyjson_val *commands[] = {yyjson_obj_get(item, "continuationEndpoint"), yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(item, "button"), "buttonRenderer"), "command")};
 for(size_t i = 0; i < _Countof(commands); ++i) {
  continue_command(commands[i], token);
  yyjson_val *nested = yyjson_obj_get(yyjson_obj_get(commands[i], "commandExecutorCommand"), "commands");
  for(size_t j = 0; j < yyjson_arr_size(nested); ++j) continue_command(yyjson_arr_get(nested, j), token);
 }
}
static media_result playlist_entry(playlist_progress *progress, yyjson_val *entry, strview *token, media_error_view *error) {
 sources_host *host = progress->host;
 if(sources_cancelled(host)) return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 if(progress->count == collection_max) {
  progress->partial = true;
  return result_ok;
 }
 if(yyjson_obj_get(entry, "continuationItemRenderer") || yyjson_obj_get(entry, "continuationItemViewModel")) {
  continue_item(entry, token);
  return result_ok;
 }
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
  const bool same_video = !memcmp(progress->ids[j], track.identifier.data, 11);
  if(key.size ? memcmp(progress->entry_ids[j], key.data, key.size) != 0 : !same_video) continue;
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
 if(text_take(&target, "VL") || text_take(&target, "browse-feedVL")) return text_equal(target, id);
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
    } else continue_item(entry, token);
   }
  }
  if(matched) return result_ok;
 }
 yyjson_val *legacy = yyjson_obj_get(yyjson_obj_get(root, "continuationContents"), "playlistVideoListContinuation");
 if(legacy) {
  yt_list_token(legacy, token, token_playlist);
  return playlist_entries(progress, yyjson_obj_get(legacy, "contents"), token, error);
 }
invalid:
 return error_bad_media(error, "invalid youtube response");
}
media_result yt_playlist(sources_host *host, strview id, strview seed, bool has_position, int64_t position, media_error_view *error) {
 const bool mix = yt_mix_id(id);
 char uri[192], browse[192];
 int n = mix ? snprintf(uri, sizeof(uri), "https://www.youtube.com/watch?v=%.*s&list=%.*s", (int)seed.size, seed.data, (int)id.size, id.data)
             : snprintf(uri, sizeof(uri), "https://www.youtube.com/playlist?list=%.*s", (int)id.size, id.data);
 if((size_t)n >= sizeof(uri)) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube request");
 snprintf(browse, sizeof(browse), "VL%.*s", (int)id.size, id.data);
 yyjson_doc *doc = nullptr;
 media_result status = mix ? yt_innertube(host, yt_web, "next", "playlistId", id, nullptr, seed, &doc, error)
                           : yt_innertube(host, yt_web, "browse", "browseId", text_from(browse), nullptr, (strview){}, &doc, error);
 if(status != result_ok) return status;
 defer yyjson_doc_free(doc);
 yyjson_val *root = yyjson_doc_get_root(doc);
 yyjson_val *metadata = yyjson_obj_get(yyjson_obj_get(root, "metadata"), "playlistMetadataRenderer");
 yyjson_val *header = yyjson_obj_get(yyjson_obj_get(root, "header"), "playlistHeaderRenderer");
 yyjson_val *contents = yyjson_obj_get(root, "contents");
 strview token = {}, outer_token = {}, mix_name = {};
 char name_buffer[1024];
 strview seen[continue_limit] = {};
 playlist_progress *progress = nullptr;
 yyjson_val *entries = nullptr;
 defer yt_free_continues(seen);
 defer free(progress);
 if(mix) {
  yyjson_val *watch = yyjson_obj_get(contents, "twoColumnWatchNextResults");
  yyjson_val *panel = yyjson_obj_get(yyjson_obj_get(watch, "playlist"), "playlist");
  entries = yyjson_obj_get(panel, "contents");
  mix_name = json_field(panel, "title");
  if(!mix_name.size) mix_name = yt_render_text(yyjson_obj_get(panel, "title"), name_buffer);
 } else {
  yyjson_val *tabs = yyjson_obj_get(yyjson_obj_get(contents, "twoColumnBrowseResultsRenderer"), "tabs");
  yyjson_val *selected = yt_selected_content(tabs, true);
  if(!yyjson_is_obj(selected)) goto invalid;
  yyjson_val *list = nullptr;
  if(!yt_find_renderer(selected, "playlistVideoListRenderer", SIZE_MAX, &list)) goto invalid;
  if(list) {
   entries = yyjson_obj_get(list, "contents");
   yt_list_token(list, &token, token_playlist);
  } else {
   yyjson_val *sections = yyjson_obj_get(yyjson_obj_get(selected, "sectionListRenderer"), "contents");
   if(!yyjson_is_arr(sections)) goto invalid;
   for(size_t i = 0; i < yyjson_arr_size(sections); ++i) {
    yyjson_val *section = yyjson_arr_get(sections, i);
    yyjson_val *item = yyjson_obj_get(section, "itemSectionRenderer");
    if(!entries && text_equal(json_field(item, "targetId"), id)) entries = yyjson_obj_get(item, "contents");
    if(entries && i > 0 && text_equal(json_field(yyjson_obj_get(yyjson_arr_get(sections, i - 1U), "itemSectionRenderer"), "targetId"), id)) continue_item(section, &outer_token);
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
 strview name = mix_name.size ? mix_name : json_field(metadata, "title");
 char author_buffer[1024];
 if(!name.size) name = yt_render_text(yyjson_obj_get(header, "title"), name_buffer);
 const strview fallback_name = text_from("youtube playlist");
 if(!name.size) name = fallback_name;
 strview author = yt_render_text(yyjson_obj_get(header, "ownerText"), author_buffer);
 if(!author.size) author = json_field(metadata, "ownerName");
 if(!author.size) author = (strview){};
 const bool will_continue = token.size && progress->count < collection_max;
 if(will_continue) {
  yt_save_label(&name, name_buffer);
  yt_save_label(&author, author_buffer);
 }
 for(size_t page = 0; token.size && progress->count < collection_max && page < continue_limit; ++page) {
  if(!yt_save_token(&seen[page], token)) return error_oom(error);
  yyjson_doc_free(doc);
  status = yt_innertube(host, yt_web, "browse", "continuation", seen[page], nullptr, (strview){}, &doc, error);
  if(status != result_ok) return status;
  token = (strview){};
  status = continue_entries(progress, yyjson_doc_get_root(doc), id, &token, error);
  if(status != result_ok) return status;
 }
 if(sources_cancelled(host)) return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 if(!progress->count) return error_set(error, media_unsupported, error_no_matches, "no available youtube playlist tracks");
 if(has_position && progress->selected < 0) return error_set(error, media_unsupported, error_no_matches, "timestamped video is not in the loaded playlist");
 progress->partial |= token.size != 0;
 collection_view collection = {.kind = mix ? collection_mix : collection_playlist,
                               .has_duration = true,
                               .identifier = id,
                               .uri = text_from(uri),
                               .source_name = text_from("youtube"),
                               .known_dur_ms = progress->duration};
 if(author.size) collection.author = author;
 if(will_continue || ((name.data == name_buffer || name.data == fallback_name.data) && (!author.size || author.data == author_buffer))) {
  yyjson_doc_free(doc);
  doc = nullptr;
 }
 if(!sources_collection(host, progress->selected, name, &collection, progress->partial)) status = error_oom(error);
 return status;
invalid:
 return error_bad_media(error, "invalid youtube response");
}
