// SPDX-License-Identifier: Apache-2.0
#include "queue.h"
#include "artist.h"
#include "music-render.h"
#include "shared.h"
#include "catalog-limits.h"
#include <stddefer.h>
#include <stdio.h>
#include <stdlib.h>
typedef struct artist_queue_state {
 size_t count;
 size_t skipped;
 bool truncated;
 strview continuation;
 char ids[collection_cap][11];
} artist_queue_state;
static strview artist_byline(yyjson_val *value, strview fallback, char output[1024]) {
 yyjson_val *runs = yyjson_obj_get(value, "runs");
 if(yyjson_arr_size(runs) <= 1000) {
  const strview names = yt_music_authors(runs, output);
  if(names.size) return names;
 }
 char rendered[1024];
 strview text = yt_render_text(value, rendered);
 size_t end = 0;
 while(end < text.size && !(text.size - end >= 3 && !memcmp(text.data + end, "\xe2\x80\xa2", 3))) ++end;
 text = yt_trim((strview){text.data, end});
 if(!label_valid(text, 1024)) text = fallback;
 if(!label_valid(text, 1024)) return (strview){};
 memcpy(output, text.data, text.size);
 return (strview){output, text.size};
}
static bool artist_track(yyjson_val *node, strview fallback_author, strview fallback_artwork, trackref *track, char title[1024], char author[1024], char uri[64]) {
 if(!yt_finite_renderer(node) || yyjson_obj_get(node, "unplayableText")) return false;
 const strview id = json_field(node, "videoId");
 if(!yt_video_id_ok(id) || !yt_endpoint_matches(yyjson_obj_get(node, "navigationEndpoint"), id)) return false;
 const strview name = yt_trim(yt_render_text(yyjson_obj_get(node, "title"), title));
 char length_buffer[1024];
 const int64_t length = yt_render_duration(yt_trim(yt_render_text(yyjson_obj_get(node, "lengthText"), length_buffer)));
 if(!label_valid(name, 1024) || length <= 0) return false;
 yyjson_val *byline = yyjson_obj_get(node, "longBylineText");
 const strview artist = artist_byline(byline ? byline : yyjson_obj_get(node, "shortBylineText"), fallback_author, author);
 if(!artist.size) return false;
 const strview artwork = yt_thumbnail(yyjson_obj_get(node, "thumbnail"));
 *track = yt_track(id, name, artist, length, artwork.size ? artwork : fallback_artwork, true, uri);
 return true;
}
static bool artist_radio_next(yyjson_val *value, strview *token) {
 *token = (strview){};
 if(!value) return true;
 if(!yyjson_is_arr(value)) return false;
 for(size_t i = 0; i < yyjson_arr_size(value); ++i) {
  yyjson_val *entry = yyjson_arr_get(value, i);
  if(!yyjson_is_obj(entry)) return false;
  yyjson_val *radio = yyjson_obj_get(entry, "nextRadioContinuationData");
  if(radio && !yt_capture_token(json_field(radio, "continuation"), token)) return false;
 }
 return true;
}
static media_result music_queue_entries(sources_host *host, yyjson_val *panel, const artist_info *artist, strview seed, size_t limit, artist_queue_state *progress,
                                        media_error_view *error) {
 yyjson_val *contents = yyjson_obj_get(panel, "contents");
 if(!yyjson_is_arr(contents)) return error_set(error, media_rejected, bad_media_err, "invalid youtube music response");
 const size_t count = yyjson_arr_size(contents);
 if(!artist_radio_next(yyjson_obj_get(panel, "continuations"), &progress->continuation)) return error_set(error, media_rejected, bad_media_err, "invalid youtube music response");
 for(size_t i = 0; i < count; ++i) {
  if(progress->count == limit) {
   progress->truncated = true;
   break;
  }
  yyjson_val *entry = yyjson_arr_get(contents, i);
  yyjson_val *node = yyjson_obj_get(entry, "playlistPanelVideoRenderer");
  if(!node) {
   yyjson_val *wrapper = yyjson_obj_get(entry, "playlistPanelVideoWrapperRenderer");
   node = yyjson_obj_get(yyjson_obj_get(wrapper, "primaryRenderer"), "playlistPanelVideoRenderer");
  }
  trackref track;
  char title[1024], author[1024], uri[64];
  if(!artist_track(node, artist ? artist->name : (strview){}, artist ? artist->artwork : (strview){}, &track, title, author, uri)) {
   ++progress->skipped;
   continue;
  }
  if(text_equal(track.identifier, seed)) continue;
  const media_result status = yt_add_unique(host, &track, progress->ids, &progress->count, error);
  if(status != result_ok) return status;
 }
 return result_ok;
}
media_result yt_music_queue(sources_host *host, const char *version, const char *country, const artist_info *artist, bool radio, const artist_queue *endpoint,
                            media_error_view *error) {
 yyjson_doc *doc = nullptr;
 artist_queue_state progress = {};
 const size_t limit = artist ? collection_max : search_max;
 const strview seed = artist ? (strview){} : endpoint->video_id;
 strview seen[continue_limit] = {};
 media_result status = yt_music_request(host, version, country, "https://music.youtube.com/youtubei/v1/next?prettyPrint=false", "playlistId", endpoint->playlist_id,
                                        endpoint->params.data, endpoint->video_id, &doc, error);
 if(status != result_ok) return status;
 defer yyjson_doc_free(doc);
 defer yt_free_continues(seen);
 yyjson_val *panel;
 status = !yt_find_renderer(yyjson_doc_get_root(doc), "playlistPanelRenderer", 65, &panel) || !panel
          ? error_set(error, media_unsupported, error_no_matches, "YouTube Music queue is unavailable")
          : music_queue_entries(host, panel, artist, seed, limit, &progress, error);
 if(status != result_ok) return status;
 strview token = progress.continuation;
 for(size_t page = 0; token.size && progress.count < (artist ? limit : 1) && page < continue_limit; ++page) {
  if(yt_saved_token(seen, page, token)) return error_set(error, media_rejected, bad_media_err, "repeated youtube music queue continuation");
  if(!yt_save_token(&seen[page], token)) return error_oom(error);
  yyjson_doc_free(doc);
  status = yt_music_request(host, version, country, "https://music.youtube.com/youtubei/v1/next?prettyPrint=false", "continuation", seen[page], nullptr, (strview){}, &doc, error);
  if(status != result_ok) return status;
  progress.continuation = (strview){};
  panel = yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(doc), "continuationContents"), "playlistPanelContinuation");
  status = yyjson_is_obj(panel) ? music_queue_entries(host, panel, artist, seed, limit, &progress, error)
                                : error_set(error, media_rejected, bad_media_err, "Invalid YouTube Music queue continuation response");
  if(status != result_ok) return status;
  token = progress.continuation;
 }
 if(!progress.count) return error_set(error, media_unsupported, error_no_matches, "no available youtube music queue tracks");
 if(!artist) return result_ok;
 const bool partial = progress.continuation.size || progress.truncated || progress.skipped > 0;
 char playlist_name[1100], artist_url[96];
 const char *suffix = radio ? " - radio" : " - top tracks";
 const int name_length = snprintf(playlist_name, sizeof(playlist_name), "%.*s%s", (int)artist->name.size, artist->name.data, suffix);
 collection_view collection = {.kind = radio ? collection_radio : collection_artist,
                               .flags = collection_has_kind | collection_has_id | collection_has_author,
                               .identifier = radio ? endpoint->playlist_id : artist->id,
                               .author = artist->name,
                               .artwork_url = artist->artwork,
                               .source_name = text_from("youtube")};
 if(artist->channel_id.size) {
  snprintf(artist_url, sizeof(artist_url), "https://music.youtube.com/channel/%.*s", (int)artist->channel_id.size, artist->channel_id.data);
  collection.author_url = text_from(artist_url);
  if(!radio) {
   collection.uri = text_from(artist_url);
   collection.flags |= collection_has_uri;
  }
 }
 return sources_collection(host, -1, (strview){playlist_name, (size_t)name_length}, &collection, partial) ? result_ok : error_oom(error);
}
media_result yt_music_related(sources_host *host, strview seed, media_error_view *error) {
 char version[65], country[3];
 const media_result status = yt_music_config(host, version, country, error);
 if(status != result_ok) return status;
 char playlist[sizeof("RDAMVM") + 11U];
 memcpy(playlist, "RDAMVM", sizeof("RDAMVM") - 1U);
 memcpy(playlist + sizeof("RDAMVM") - 1U, seed.data, 11);
 playlist[sizeof(playlist) - 1U] = 0;
 const artist_queue endpoint = {.playlist_id = text_from(playlist), .params = text_from("wAEB"), .video_id = seed};
 return yt_music_queue(host, version, country, nullptr, false, &endpoint, error);
}
