// SPDX-License-Identifier: Apache-2.0
#include "music-render.h"
#include <stddefer.h>
#include "page.h"
#include "shared.h"
#include "catalog-limits.h"
#include <stdio.h>
#include <stdlib.h>
#include <threads.h>
typedef struct music_config_probe {
 sources_host *host;
 char *version;
 char *country;
 bool found;
} music_config_probe;
static bool music_config_present(void *opaque, strview prefix) {
 music_config_probe *probe = opaque;
 yyjson_doc *doc = yt_extract_page(probe->host, prefix, "ytcfg.set(");
 probe->found = doc && yt_browse_client(doc, "WEB_REMIX", probe->version, probe->country);
 yyjson_doc_free(doc);
 return probe->found;
}
static media_result music_config_fetch(sources_host *host, char version[65], char country[3], media_error_view *error) {
 const strview headers[] = {text_from("Accept-Language: en-US,en;q=0.9")};
 music_config_probe probe = {.host = host, .version = version, .country = country};
 const sources_http request = {.url = text_from("https://music.youtube.com/?hl=en"),
                               .user_agent = text_from(browser_user_agent),
                               .headers = headers,
                               .header_count = _Countof(headers),
                               .body_enough = music_config_present,
                               .body_context = &probe};
 strview body = {};
 HttpReply *owner = nullptr;
 media_result status = sources_get(host, &request, &body, &owner, error);
 if(status != result_ok) return status;
 if(!probe.found) (void)music_config_present(&probe, body);
 reply_free(owner);
 if(sources_cancelled(host)) return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 return probe.found ? result_ok : error_set(error, media_unsupported, error_no_source, "youtube music public configuration unavailable");
}
static once_flag music_config_once = ONCE_FLAG_INIT;
static mtx_t music_config_mutex;
static char music_version[65], music_country[3];
static void music_config_init(void) { mtx_init(&music_config_mutex, mtx_plain); }
static bool music_config_copy(char version[65], char country[3]) {
 call_once(&music_config_once, music_config_init);
 mtx_lock(&music_config_mutex);
 const bool valid = music_version[0] != 0;
 if(valid) {
  memcpy(version, music_version, sizeof(music_version));
  memcpy(country, music_country, sizeof(music_country));
 }
 mtx_unlock(&music_config_mutex);
 return valid;
}
static void music_config_update(const char version[65], const char country[3], bool valid) {
 mtx_lock(&music_config_mutex);
 if(valid) {
  memcpy(music_version, version, sizeof(music_version));
  memcpy(music_country, country, sizeof(music_country));
 } else if(!strcmp(version, music_version) && !strcmp(country, music_country)) {
  music_version[0] = 0;
 }
 mtx_unlock(&music_config_mutex);
}
media_result yt_music_config(sources_host *host, char version[65], char country[3], media_error_view *error) {
 if(music_config_copy(version, country)) return result_ok;
 const media_result status = music_config_fetch(host, version, country, error);
 if(status == result_ok) music_config_update(version, country, true);
 return status;
}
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
  const size_t separator = used ? 2 : 0;
  if(!label_valid(part, 1024) || part.size + separator > 1024U - used) continue;
  size_t previous = 0;
  while(previous < i && !text_equal(part, linked_artist(yyjson_arr_get(runs, previous)))) ++previous;
  if(previous != i) continue;
  if(separator) memcpy(output + used, ", ", separator);
  memcpy(output + used + separator, part.data, part.size);
  used += separator + part.size;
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
 if(!yt_video_id_ok(id) || !yt_identity_matches(node, "videoId", id) || !yt_identity_matches(item_data, "videoId", id) || !yt_endpoint_matches(endpoint, id)) return false;
 yyjson_val *columns = yyjson_obj_get(node, "flexColumns");
 yyjson_val *title_text = music_column(columns, 0, "musicResponsiveListItemFlexColumnRenderer");
 yyjson_val *title_runs = yyjson_obj_get(title_text, "runs");
 for(size_t i = 0; i < yyjson_arr_size(title_runs); ++i)
  if(!yt_endpoint_matches(yyjson_obj_get(yyjson_arr_get(title_runs, i), "navigationEndpoint"), id)) return false;
 const strview name = yt_render_text(title_text, title);
 if(!label_valid(name, 1024)) return false;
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
 for(size_t i = 0; i < detail.size;) {
  size_t end = i;
  while(end < detail.size && !(detail.size - end >= 3 && !memcmp(detail.data + end, "\xe2\x80\xa2", 3))) ++end;
  strview part = yt_trim((strview){detail.data + i, end - i});
  if((ms = duration_label(part))) {
   if(!duration) duration = ms;
  } else if(!fallback.size && label_valid(part, 1024) && !text_is(part, "Song") && !text_is(part, "Video") && !text_is(part, "Album") && !text_is(part, "Single") &&
            !text_is(part, "EP")) {
   bool excluded = part.size == 4 && ascii_digit((unsigned char)part.data[0]) && ascii_digit((unsigned char)part.data[1]) && ascii_digit((unsigned char)part.data[2]) &&
                   ascii_digit((unsigned char)part.data[3]);
   for(size_t j = 0; j < yyjson_arr_size(runs) && !excluded; ++j) {
    yyjson_val *run = yyjson_arr_get(runs, j);
    strview type = yt_page_kind(run);
    excluded = (text_is(type, "MUSIC_PAGE_TYPE_ALBUM") || text_is(type, "MUSIC_PAGE_TYPE_PLAYLIST")) && text_equal(yt_trim(json_field(run, "text")), part);
   }
   if(!excluded) fallback = part;
  }
  if(end == detail.size) break;
  i = end + 3;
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
media_result yt_music_request(sources_host *host, const char *version, const char *country, const char *url, const char *key, strview value, const char *params, strview video_id,
                              yyjson_doc **out, media_error_view *error) {
 *out = nullptr;
 yyjson_mut_doc *payload = yyjson_mut_doc_new(nullptr);
 if(!payload) return error_oom(error);
 yyjson_mut_val *root = yyjson_mut_obj(payload);
 yyjson_mut_doc_set_root(payload, root);
 yyjson_mut_val *context = yyjson_mut_obj_add_obj(payload, root, "context");
 yyjson_mut_val *client = yyjson_mut_obj_add_obj(payload, context, "client");
 size_t length = 0;
 char *json = nullptr;
 if(yyjson_mut_obj_add_str(payload, client, "clientName", "WEB_REMIX") && yyjson_mut_obj_add_str(payload, client, "clientVersion", version) &&
    yyjson_mut_obj_add_str(payload, client, "hl", "en") && yyjson_mut_obj_add_str(payload, client, "gl", country) &&
    yyjson_mut_obj_add_strn(payload, root, key, value.data, value.size) && (!params || yyjson_mut_obj_add_str(payload, root, "params", params)) &&
    (!video_id.data || yyjson_mut_obj_add_strn(payload, root, "videoId", video_id.data, video_id.size)))
  json = yyjson_mut_write(payload, 0, &length);
 yyjson_mut_doc_free(payload);
 if(!json) return error_oom(error);
 const strview headers[] = {text_from("Content-Type: application/json"), text_from("Accept-Language: en-US,en;q=0.9")};
 long http_status = 0;
 const sources_http request = {
 .url = text_from(url), .http_status = &http_status, .user_agent = text_from(browser_user_agent), .body = {json, length}, .headers = headers, .header_count = _Countof(headers)};
 strview body = {};
 HttpReply *owner = nullptr;
 media_result status = sources_get(host, &request, &body, &owner, error);
 free(json);
 if(status != result_ok) {
  if(http_status == 400) music_config_update(version, country, false);
  return status;
 }
 yyjson_doc *doc = body.size <= 4UL * 1024UL * 1024UL ? yyjson_read(body.data, body.size, 0) : nullptr;
 reply_free(owner);
 if(sources_cancelled(host)) {
  yyjson_doc_free(doc);
  return error_set(error, result_cancelled, error_cancelled, "sources cancelled");
 }
 if(!doc || !yyjson_is_obj(yyjson_doc_get_root(doc)) || yyjson_obj_get(yyjson_doc_get_root(doc), "error")) {
  yyjson_doc_free(doc);
  music_config_update(version, country, false);
  return error_set(error, media_rejected, bad_media_err, "invalid youtube music response");
 }
 *out = doc;
 return result_ok;
}
yyjson_val *yt_music_sections(yyjson_val *content) { return yyjson_obj_get(yyjson_obj_get(content, "sectionListRenderer"), "contents"); }
yyjson_val *yt_selected_content(yyjson_val *tabs) {
 for(size_t i = 0; i < yyjson_arr_size(tabs); ++i) {
  yyjson_val *tab = yyjson_obj_get(yyjson_arr_get(tabs, i), "tabRenderer");
  if(yyjson_is_true(yyjson_obj_get(tab, "selected")) || yyjson_arr_size(tabs) == 1) return yyjson_obj_get(tab, "content");
 }
 return nullptr;
}
media_result yt_music_search(sources_host *host, strview query, media_error_view *error) {
 query = yt_trim(query);
 if(!query.size) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube music request");
 for(size_t i = 0; i < query.size; ++i)
  if((unsigned char)query.data[i] < 32 || query.data[i] == 127) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube music request");
 yyjson_doc *doc = nullptr;
 char version[65] = {}, country[3] = {};
 media_result status = yt_music_config(host, version, country, error);
 if(status != result_ok) return status;
 status = yt_music_request(host, version, country, "https://music.youtube.com/youtubei/v1/search?prettyPrint=false", "query", query, "EgWKAQIIAWoKEAoQAxAEEAkQBQ==", (strview){},
                           &doc, error);
 if(status != result_ok) return status;
 defer yyjson_doc_free(doc);
 yyjson_val *data = yyjson_doc_get_root(doc);
 yyjson_val *tabs = yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(data, "contents"), "tabbedSearchResultsRenderer"), "tabs");
 yyjson_val *sections = yt_music_sections(yt_selected_content(tabs));
 if(!yyjson_is_arr(sections)) {
  music_config_update(version, country, false);
  return error_set(error, media_rejected, bad_media_err, "invalid youtube music response");
 }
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
