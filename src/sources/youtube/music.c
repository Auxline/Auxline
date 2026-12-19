// SPDX-License-Identifier: Apache-2.0
#include "music.h"
#include "../metadata.h"
#include <stddefer.h>
#include "shared.h"
#include "catalog-limits.h"
#include <stdlib.h>
static yyjson_val *music_column(yyjson_val *columns, size_t index, const char *kind) { return yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(columns, index), kind), "text"); }
static strview yt_page_kind(yyjson_val *run) {
 yyjson_val *browse = yyjson_obj_get(yyjson_obj_get(run, "navigationEndpoint"), "browseEndpoint");
 return json_field(yyjson_obj_get(yyjson_obj_get(browse, "browseEndpointContextSupportedConfigs"), "browseEndpointContextMusicConfig"), "pageType");
}
static strview linked_artist(yyjson_val *run) {
 const strview type = yt_page_kind(run);
 return text_is(type, "MUSIC_PAGE_TYPE_ARTIST") || text_is(type, "MUSIC_PAGE_TYPE_USER_CHANNEL") ? yt_trim(json_field(run, "text")) : (strview){};
}
strview yt_music_authors(yyjson_val *runs, char output[1024]) {
 size_t used = 0;
 const size_t count = yyjson_arr_size(runs);
 for(size_t i = 0; i < count; ++i) {
  const strview part = linked_artist(yyjson_arr_get(runs, i));
  if(!part.size || part.size + (used ? 2 : 0) > 1024U - used) continue;
  size_t previous = 0;
  while(previous < i && !text_equal(part, linked_artist(yyjson_arr_get(runs, previous)))) ++previous;
  if(previous == i) (void)artist_append(output, 1024, &used, part);
 }
 return used ? (strview){output, used} : (strview){};
}
static int64_t duration_label(strview part) { return part.size && memchr(part.data, ':', part.size) ? yt_render_duration(part) : 0; }
bool yt_music_track(yyjson_val *node, trackref *track, char title[1024], char author[1024], char uri[64], strview album_author, strview album_artwork) {
 if(!yt_finite_renderer(node) || text_is(json_field(node, "musicItemRendererDisplayPolicy"), "MUSIC_ITEM_RENDERER_DISPLAY_POLICY_GREY_OUT")) return false;
 yyjson_val *endpoint = yyjson_obj_get(node, "navigationEndpoint");
 yyjson_val *item_data = yyjson_obj_get(node, "playlistItemData");
 strview id = json_field(item_data, "videoId");
 if(!id.data) id = json_field(yyjson_obj_get(endpoint, "watchEndpoint"), "videoId");
 if(!id.data) id = json_field(node, "videoId");
 if(!yt_video_id_ok(id)) return false;
 yyjson_val *columns = yyjson_obj_get(node, "flexColumns");
 yyjson_val *title_text = music_column(columns, 0, "musicResponsiveListItemFlexColumnRenderer");
 const strview name = yt_render_text(title_text, title);
 if(!name.size) return false;
 yyjson_val *details = music_column(columns, 1, "musicResponsiveListItemFlexColumnRenderer");
 yyjson_val *runs = yyjson_obj_get(details, "runs");
 yyjson_val *fixed = yyjson_obj_get(node, "fixedColumns");
 char label[1024], detail_buffer[1024];
 int64_t duration = 0, ms;
 for(size_t i = 0; i < yyjson_arr_size(fixed) && !duration; ++i) {
  strview part = yt_trim(yt_render_text(music_column(fixed, i, "musicResponsiveListItemFixedColumnRenderer"), label));
  duration = duration_label(part);
 }
 strview detail = yt_render_text(details, detail_buffer);
 strview fallback = {};
 while(detail.size) {
  const strview part = yt_bullet(&detail);
  if((ms = duration_label(part))) {
   if(!duration) duration = ms;
  } else if(!fallback.size && part.size && !text_is(part, "Song") && !text_is(part, "Video") && !text_is(part, "Album") && !text_is(part, "Single") && !text_is(part, "EP")) {
   bool excluded = part.size == 4 && ascii_digit((unsigned char)part.data[0]) && ascii_digit((unsigned char)part.data[1]) && ascii_digit((unsigned char)part.data[2]) &&
                   ascii_digit((unsigned char)part.data[3]);
   for(size_t j = 0; j < yyjson_arr_size(runs) && !excluded; ++j) {
    yyjson_val *run = yyjson_arr_get(runs, j);
    strview type = yt_page_kind(run);
    excluded = (text_is(type, "MUSIC_PAGE_TYPE_ALBUM") || text_is(type, "MUSIC_PAGE_TYPE_PLAYLIST")) && text_equal(yt_trim(json_field(run, "text")), part);
   }
   if(!excluded) fallback = part;
  }
 }
 if(!duration) return false;
 strview artist = yt_music_authors(runs, author);
 if(!artist.size && fallback.size) {
  memcpy(author, fallback.data, fallback.size);
  artist = (strview){author, fallback.size};
 }
 if(!artist.size) artist = album_author.size ? album_author : text_from("unknown artist");
 strview artwork = yt_thumbnail(yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(node, "thumbnail"), "musicThumbnailRenderer"), "thumbnail"));
 *track = yt_track(id, name, artist, duration, artwork.size ? artwork : album_artwork, true, uri);
 return true;
}
media_result yt_innertube(sources_host *host, yt_client client, const char *endpoint, const char *key, strview value, const char *params, strview video_id, yyjson_doc **out,
                          media_error_view *error) {
 *out = nullptr;
 static const char *const names[] = {"WEB", "WEB_REMIX", "TVHTML5_SIMPLY_EMBEDDED_PLAYER"}, *const versions[] = {"2.20250101.00.00", "1.20261213.16.00", "2.0"};
 char url[80];
 snprintf(url, sizeof(url), "https://%s.youtube.com/youtubei/v1/%s?prettyPrint=false", client == yt_music ? "music" : "www", endpoint);
 yyjson_mut_doc *payload = yyjson_mut_doc_new(nullptr);
 if(!payload) return error_oom(error);
 yyjson_mut_val *root = yyjson_mut_obj(payload);
 yyjson_mut_doc_set_root(payload, root);
 yyjson_mut_val *context = yyjson_mut_obj_add_obj(payload, root, "context");
 yyjson_mut_val *context_client = yyjson_mut_obj_add_obj(payload, context, "client");
 size_t length = 0;
 char *json = nullptr;
 if(yyjson_mut_obj_add_str(payload, context_client, "clientName", names[client]) && yyjson_mut_obj_add_str(payload, context_client, "clientVersion", versions[client]) &&
    yyjson_mut_obj_add_str(payload, context_client, "hl", "en") && yyjson_mut_obj_add_strn(payload, root, key, value.data, value.size) &&
    (!params || yyjson_mut_obj_add_str(payload, root, "params", params)) && (!video_id.data || yyjson_mut_obj_add_strn(payload, root, "videoId", video_id.data, video_id.size)))
  json = yyjson_mut_write(payload, 0, &length);
 yyjson_mut_doc_free(payload);
 if(!json) return error_oom(error);
 const strview headers[] = {text_from("Content-Type: application/json"), text_from("Accept-Language: en-US,en;q=0.9")};
 const sources_http request = {.url = text_from(url), .user_agent = text_from(browser_user_agent), .body = {json, length}, .headers = headers, .header_count = _Countof(headers)};
 strview body = {};
 HttpReply *owner = nullptr;
 media_result status = sources_get(host, &request, &body, &owner, error);
 free(json);
 if(status != result_ok) return status;
 yyjson_doc *doc = json_parse(body);
 reply_free(owner);
 if(sources_cancelled(host)) {
  yyjson_doc_free(doc);
  return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 }
 if(!doc || yyjson_obj_get(yyjson_doc_get_root(doc), "error")) {
  yyjson_doc_free(doc);
  return error_set(error, media_rejected, bad_media_err, "invalid youtube response");
 }
 *out = doc;
 return result_ok;
}
yyjson_val *yt_music_sections(yyjson_val *content) { return yyjson_obj_get(yyjson_obj_get(content, "sectionListRenderer"), "contents"); }
yyjson_val *yt_selected_content(yyjson_val *tabs, bool strict) {
 yyjson_val *selected = nullptr;
 const size_t count = yyjson_arr_size(tabs);
 for(size_t i = 0; i < count; ++i) {
  yyjson_val *tab = yyjson_obj_get(yyjson_arr_get(tabs, i), "tabRenderer");
  if(!yyjson_is_true(yyjson_obj_get(tab, "selected")) && (strict || count != 1)) continue;
  if(selected) return nullptr;
  selected = yyjson_obj_get(tab, "content");
  if(!strict) break;
 }
 return selected;
}
media_result yt_music_search(sources_host *host, strview query, media_error_view *error) {
 query = yt_trim(query);
 if(!query.size) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube music request");
 yyjson_doc *doc = nullptr;
 media_result status = yt_innertube(host, yt_music, "search", "query", query, "EgWKAQIIAWoKEAoQAxAEEAkQBQ==", (strview){}, &doc, error);
 if(status != result_ok) return status;
 defer yyjson_doc_free(doc);
 yyjson_val *data = yyjson_doc_get_root(doc);
 yyjson_val *tabs = yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(data, "contents"), "tabbedSearchResultsRenderer"), "tabs");
 yyjson_val *sections = yt_music_sections(yt_selected_content(tabs, false));
 if(!yyjson_is_arr(sections)) return error_set(error, media_rejected, bad_media_err, "invalid youtube music response");
 char seen[search_cap][11];
 size_t found = 0;
 for(size_t i = 0; i < yyjson_arr_size(sections) && found < search_max; ++i) {
  yyjson_val *section = yyjson_arr_get(sections, i);
  yyjson_val *shelf = yyjson_obj_get(section, "musicShelfRenderer");
  if(!shelf) shelf = yyjson_obj_get(section, "musicPlaylistShelfRenderer");
  yyjson_val *items = yyjson_obj_get(shelf, "contents");
  for(size_t j = 0; j < yyjson_arr_size(items) && found < search_max; ++j) {
   trackref track;
   char title[1024], author[1024], uri[64];
   if(!yt_music_track(yyjson_obj_get(yyjson_arr_get(items, j), "musicResponsiveListItemRenderer"), &track, title, author, uri, (strview){}, (strview){})) continue;
   status = yt_add_unique(host, &track, seen, &found, error);
   if(status != result_ok) return status;
  }
 }
 return found ? result_ok : error_set(error, media_unsupported, error_no_matches, "no supported youtube music results");
}
