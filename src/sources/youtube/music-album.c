// SPDX-License-Identifier: Apache-2.0
#include "music-render.h"
#include <stddefer.h>
#include "page.h"
#include "shared.h"
#include "catalog-limits.h"
#include <stdio.h>
#include <stdlib.h>
static yyjson_val *music_shelf(yyjson_val *sections, const char *first, const char *second) {
 for(size_t i = 0; i < yyjson_arr_size(sections); ++i) {
  yyjson_val *section = yyjson_arr_get(sections, i);
  yyjson_val *shelf = yyjson_obj_get(section, first);
  if(!shelf && second) shelf = yyjson_obj_get(section, second);
  if(shelf) return shelf;
 }
 return nullptr;
}
static bool album_token(yyjson_val *shelf, strview *token) {
 if(!yt_legacy_token(shelf, token)) return false;
 yyjson_val *items = yyjson_obj_get(shelf, "continuations");
 for(size_t i = 0; i < yyjson_arr_size(items); ++i) {
  yyjson_val *reload = yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(items, i), "continuation"), "reloadContinuationData");
  if(reload && !yt_capture_token(json_field(reload, "continuation"), token)) return false;
 }
 return true;
}
typedef struct album_progress {
 size_t count, scanned;
 uint64_t duration;
 char ids[collection_cap][11];
} album_progress;
static media_result album_append(sources_host *host, album_progress *progress, yyjson_val *shelf, strview author, strview artwork, strview *token, media_error_view *error) {
 yyjson_val *items = yyjson_obj_get(shelf, "contents");
 if(!yyjson_is_arr(items) || !album_token(shelf, token)) return error_set(error, media_rejected, bad_media_err, "invalid youtube music response");
 progress->scanned += yyjson_arr_size(items);
 for(size_t i = 0; i < yyjson_arr_size(items) && progress->count < collection_max; ++i) {
  char title[1024], artist[1024], uri[64];
  trackref track;
  if(!yt_music_track(yyjson_obj_get(yyjson_arr_get(items, i), "musicResponsiveListItemRenderer"), &track, title, artist, uri, author, artwork)) continue;
  const size_t before = progress->count;
  const media_result status = yt_add_unique(host, &track, progress->ids, &progress->count, error);
  if(status != result_ok) return status;
  if(progress->count != before) progress->duration += (uint64_t)track.length_ms;
 }
 return result_ok;
}
media_result yt_music_album(sources_host *host, strview id, media_error_view *error) {
 char version[65], country[3];
 media_result status = yt_music_config(host, version, country, error);
 if(status != result_ok) return status;
 yyjson_doc *doc = nullptr;
 status = yt_music_request(host, version, country, "https://music.youtube.com/youtubei/v1/browse?prettyPrint=false", "browseId", id, nullptr, (strview){}, &doc, error);
 if(status != result_ok) return status;
 strview seen[continue_limit] = {};
 char *artwork_storage = nullptr;
 yyjson_val *root = yyjson_doc_get_root(doc);
 yyjson_val *contents = yyjson_obj_get(root, "contents");
 yyjson_val *layout = yyjson_obj_get(contents, "twoColumnBrowseResultsRenderer");
 if(!layout) layout = yyjson_obj_get(contents, "singleColumnBrowseResultsRenderer");
 yyjson_val *tab = yt_selected_content(yyjson_obj_get(layout, "tabs"));
 yyjson_val *header = music_shelf(yt_music_sections(tab), "musicResponsiveHeaderRenderer", nullptr);
 if(!header) header = yyjson_obj_get(yyjson_obj_get(root, "header"), "musicDetailHeaderRenderer");
 char title[1024], author_buffer[1024], subtitle_buffer[1024], uri[192];
 strview name = yt_render_text(yyjson_obj_get(header, "title"), title);
 strview subtitle = yt_render_text(yyjson_obj_get(header, "subtitle"), subtitle_buffer);
 size_t separator = 0;
 while(separator < subtitle.size && !(subtitle.size - separator >= 3 && !memcmp(subtitle.data + separator, "\xe2\x80\xa2", 3))) ++separator;
 strview kind = yt_trim((strview){subtitle.data, separator});
 defer {
  free(artwork_storage);
  yt_free_continues(seen);
  yyjson_doc_free(doc);
 }
 if(!label_valid(name, 1024) || (!text_is(kind, "Album") && !text_is(kind, "Single") && !text_is(kind, "EP")))
  return error_set(error, media_rejected, bad_media_err, "youtube music album header unavailable");
 const bool is_album = text_is(kind, "Album");
 strview author = yt_render_text(yyjson_obj_get(header, "straplineTextOne"), author_buffer);
 if(!label_valid(author, 1024)) author = (strview){};
 yyjson_val *thumb = yyjson_obj_get(header, "thumbnail");
 strview artwork = yt_thumbnail(yyjson_obj_get(yyjson_obj_get(thumb, "musicThumbnailRenderer"), "thumbnail"));
 if(!artwork.size) artwork = yt_thumbnail(yyjson_obj_get(yyjson_obj_get(thumb, "croppedSquareThumbnailRenderer"), "thumbnail"));
 yyjson_val *secondary = yyjson_obj_get(layout, "secondaryContents");
 yyjson_val *shelf = music_shelf(yt_music_sections(secondary ? secondary : tab), "musicShelfRenderer", "musicPlaylistShelfRenderer");
 album_progress progress = {};
 strview token = {};
 status = album_append(host, &progress, shelf, author, artwork, &token, error);
 if(status != result_ok) return status;
 if(token.size && progress.count < collection_max) {
  if(name.data != title) {
   memcpy(title, name.data, name.size);
   name.data = title;
  }
  if(author.size && author.data != author_buffer) {
   memcpy(author_buffer, author.data, author.size);
   author.data = author_buffer;
  }
  if(artwork.size) {
   artwork_storage = malloc(artwork.size);
   if(!artwork_storage) return error_oom(error);
   memcpy(artwork_storage, artwork.data, artwork.size);
   artwork.data = artwork_storage;
  }
 }
 for(size_t i = 0; token.size && progress.count < collection_max && i < continue_limit; ++i) {
  if(!yt_save_token(&seen[i], token)) return error_oom(error);
  yyjson_doc_free(doc);
  status = yt_music_request(host, version, country, "https://music.youtube.com/youtubei/v1/browse?prettyPrint=false", "continuation", seen[i], nullptr, (strview){}, &doc, error);
  if(status != result_ok) return status;
  yyjson_val *continuation = yyjson_obj_get(yyjson_doc_get_root(doc), "continuationContents");
  shelf = yyjson_obj_get(continuation, "musicShelfContinuation");
  if(!shelf) shelf = yyjson_obj_get(continuation, "musicPlaylistShelfContinuation");
  token = (strview){};
  status = album_append(host, &progress, shelf, author, artwork, &token, error);
  if(status != result_ok) return status;
  if(token.size && yt_saved_token(seen, i + 1, token)) return error_set(error, media_rejected, bad_media_err, "repeated album continuation");
 }
 if(!progress.count) return error_set(error, media_unsupported, error_no_matches, "no available youtube music album tracks");
 snprintf(uri, sizeof(uri), "https://music.youtube.com/browse/%.*s", (int)id.size, id.data);
 collection_view collection = {.flags = collection_has_id | collection_has_uri | collection_duration,
                               .identifier = id,
                               .uri = text_from(uri),
                               .source_name = text_from("youtube"),
                               .artwork_url = artwork,
                               .known_dur_ms = progress.duration,
                               .loaded_tracks = progress.count};
 if(is_album) {
  collection.kind = collection_album;
  collection.flags |= collection_has_kind;
 }
 if(author.size) {
  collection.author = author;
  collection.flags |= collection_has_author;
 }
 if(!sources_collection(host, -1, name, &collection, token.size || progress.count < progress.scanned)) status = error_oom(error);
 return status;
}
