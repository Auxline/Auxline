// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "ascii.h"
#include "search.h"
#include "catalog-limits.h"
#include "../../media/fetch/labels.h"
#include "../public-streams.h"
#include "html.h"
#include "internal/source-url.h"
#include <stdio.h>
#include <stdlib.h>
bool bc_host_matches(strview host) {
 if(host.size <= 13 || host.size > 253 || !srcurl_matches_domain(host.data, host.size, "bandcamp.com", 12)) return false;
 const size_t label = host.size - 13;
 if(!label || label > 63 || host.data[0] == '-' || host.data[label - 1] == '-') return false;
 for(size_t i = 0; i < label; ++i) {
  const char c = host.data[i];
  if(!ascii_alnum((unsigned char)c) && c != '-') return false;
 }
 return true;
}
bool bc_url(strview input, strview *host, strview *url, bool *album) {
 if(!text_starts_ci(input, "https://") || input.size > 2048) return false;
 const char *end = input.data + input.size;
 const char *slash = memchr(input.data + 8, '/', input.size - 8);
 if(!slash) return false;
 *host = (strview){input.data + 8, (size_t)(slash - input.data - 8)};
 if(!bc_host_matches(*host)) return false;
 const char *p = slash;
 while(p < end && *p != '?' && *p != '#') ++p;
 strview path = {slash, (size_t)(p - slash)};
 *album = text_starts(path, "/album/");
 if(path.size && path.data[path.size - 1] == '/') --path.size;
 if((!*album && !text_starts(path, "/track/")) || path.size <= 7 || memchr(path.data + 7, '/', path.size - 7)) return false;
 *url = (strview){input.data, (size_t)(p - input.data)};
 return srcurl_check_ref(url->data, url->size) == source_url_ok;
}
static strview bc_identity(uint64_t band, uint64_t track, char buffer[64]) {
 const int n = snprintf(buffer, 64, "bandcamp:track:%llu:%llu", (unsigned long long)band, (unsigned long long)track);
 return band && track && n > 0 && n < 64 ? text_from(buffer) : (strview){};
}
static bool bc_parse_id(strview id, uint64_t *band, uint64_t *track) {
 const char prefix[] = "bandcamp:track:";
 if(!text_starts(id, prefix) || id.size >= 64) return false;
 const char *start = id.data + sizeof(prefix) - 1U;
 const size_t length = id.size - (sizeof(prefix) - 1U);
 const char *split = memchr(start, ':', length);
 if(!split) return false;
 const size_t first = (size_t)(split - start);
 return ascii_uint(start, first, 10, UINT64_MAX, band) && *band && ascii_uint(split + 1, length - first - 1, 10, UINT64_MAX, track) && *track;
}
media_result bc_details(uint64_t band, uint64_t track, fetch_session *session, cancel_check cancelled, void *context, yyjson_doc **doc, media_error_view *error) {
 char url[256];
 const int n =
 snprintf(url, sizeof(url), "https://bandcamp.com/api/mobile/24/tralbum_details?band_id=%llu&tralbum_id=%llu&tralbum_type=t", (unsigned long long)band, (unsigned long long)track);
 if(n <= 0 || (size_t)n >= sizeof(url)) return result_bad_arg;
 const strview headers[] = {text_from("Accept: application/json")};
 const fetch_request req = {.url = text_from(url),
                            .allowed_host = text_from("bandcamp.com"),
                            .user_agent = text_from("Mozilla/5.0"),
                            .headers = headers,
                            .header_count = _Countof(headers),
                            .response_limit = 1024U * 1024U,
                            .is_cancelled = cancelled,
                            .cancel_context = context,
                            .session = session};
 HttpReply *body = nullptr;
 long code = 0;
 media_result status = sources_fetch(&req, &body, &code, error);
 if(status == result_ok) {
  if(code == 200) *doc = yyjson_read((const char *)body->data, body->size, 0);
  if(!*doc) status = error_set(error, media_rejected, error_network, "bandcamp track metadata unavailable");
 }
 reply_free(body);
 return status;
}
static const yyjson_val *bc_details_track(const yyjson_val *root, uint64_t band, uint64_t track) {
 if(yyjson_get_uint(yyjson_obj_get(root, "id")) != track || !text_is(json_field(root, "type"), "t")) return nullptr;
 const yyjson_val *tracks = yyjson_obj_get(root, "tracks");
 for(size_t i = 0; i < yyjson_arr_size(tracks); ++i) {
  const yyjson_val *item = yyjson_arr_get(tracks, i);
  if(yyjson_get_uint(yyjson_obj_get(item, "track_id")) == track && yyjson_get_uint(yyjson_obj_get(item, "band_id")) == band &&
     yyjson_is_true(yyjson_obj_get(item, "is_streamable")))
   return item;
 }
 return nullptr;
}
static strview bc_details_stream(const yyjson_val *track) {
 strview url = json_field(yyjson_obj_get(track, "streaming_url"), "mp3-128");
 return text_starts(url, "https://bandcamp.com/stream_redirect?") && url_check_limit(url.data, url.size, 8192) == source_url_ok ? url : (strview){};
}
static int read_attribute(strview html, const char *key, yyjson_doc **doc) {
 const char *start = html_find(html, key);
 if(!start) return 0;
 start += strlen(key);
 const char *end = memchr(start, '"', (size_t)(html.data + html.size - start));
 if(!end) return 0;
 const size_t length = (size_t)(end - start);
 char *decoded = malloc(length ? length : 1);
 if(!decoded) return -1;
 const strview data = html_decode((strview){start, length}, decoded, length);
 if(data.size) *doc = yyjson_read(data.data, data.size, 0);
 free(decoded);
 return 1;
}
static media_result bc_page(strview id, cancel_check cancelled, void *context, yyjson_doc **doc, strview *canonical, bool *album, uint64_t *band, media_error_view *error) {
 strview host;
 if(!bc_url(id, &host, canonical, album)) return error_bad_media(error, "invalid bandcamp request");
 static const sources_html_part parts[] = {{"data-band=\"", "\""}, {"data-tralbum=\"", "\""}};
 const fetch_request request = {.url = *canonical,
                                .allowed_host = host,
                                .user_agent = text_from("Mozilla/5.0"),
                                .response_limit = 4U * 1024U * 1024U,
                                .is_cancelled = cancelled,
                                .cancel_context = context,
                                .html_parts = parts,
                                .html_part_count = _Countof(parts)};
 HttpReply *body = nullptr;
 long code = 0;
 media_result status = sources_fetch(&request, &body, &code, error);
 if(status != result_ok) return status;
 defer reply_free(body);
 if(code != 200) return error_set(error, media_rejected, error_network, "independent catalog request failed");
 const strview html = reply_text(body);
 yyjson_doc *band_doc = nullptr;
 const int found = read_attribute(html, parts[0].open, &band_doc);
 if(found < 0) return result_oom;
 if(found) *band = yyjson_get_uint(yyjson_obj_get(yyjson_doc_get_root(band_doc), "id"));
 yyjson_doc_free(band_doc);
 if(read_attribute(html, parts[1].open, doc) < 0) return result_oom;
 return *doc ? result_ok : error_set(error, media_rejected, error_network, "bandcamp release data unavailable");
}
static strview bc_stream(const yyjson_val *track) {
 const strview url = json_field(yyjson_obj_get(track, "file"), "mp3-128");
 if(!text_starts(url, "https://") || url_check_limit(url.data, url.size, 8192) != source_url_ok) return (strview){};
 const char *slash = memchr(url.data + 8, '/', url.size - 8);
 return slash && srcurl_matches_domain(url.data + 8, (size_t)(slash - url.data - 8), "bcbits.com", 10) ? url : (strview){};
}
static strview bc_artwork_id(uint64_t art, char *buffer, size_t capacity) {
 const int n = snprintf(buffer, capacity, "https://f4.bcbits.com/img/a%010llu_10.jpg", (unsigned long long)art);
 return art && n > 0 && (size_t)n < capacity ? text_from(buffer) : (strview){};
}
static strview bc_artwork(const yyjson_val *root, char *buffer, size_t capacity) { return bc_artwork_id(yyjson_get_uint(yyjson_obj_get(root, "art_id")), buffer, capacity); }
static media_result bc_append(results_builder *builder, const yyjson_val *root, strview canonical, bool album, uint64_t band, size_t limit) {
 const yyjson_val *tracks = yyjson_obj_get(root, "trackinfo");
 const strview author = json_field(root, "artist");
 const char *slash = memchr(canonical.data + 8, '/', canonical.size - 8);
 if(!slash) return result_bad_arg;
 const size_t origin_size = (size_t)(slash - canonical.data);
 char artwork[128];
 const strview image = bc_artwork(root, artwork, sizeof(artwork));
 const uint64_t current = yyjson_get_uint(yyjson_obj_get(yyjson_obj_get(root, "current"), "id"));
 for(size_t i = 0; i < yyjson_arr_size(tracks) && results_count(builder) < limit; ++i) {
  const yyjson_val *track = yyjson_arr_get(tracks, i);
  if(!album && yyjson_get_uint(yyjson_obj_get(track, "track_id")) != current && yyjson_arr_size(tracks) != 1) continue;
  const double seconds = yyjson_get_num(yyjson_obj_get(track, "duration"));
  const strview path = json_field(track, "title_link");
  if(!bc_stream(track).size || !(seconds > 0 && seconds <= 8'640'000) || !text_starts(path, "/track/") || path.size > 1500) continue;
  char uri[2049];
  const int n = snprintf(uri, sizeof(uri), "%.*s%.*s", (int)origin_size, canonical.data, (int)path.size, path.data);
  strview host, verified;
  bool ignored;
  if(n <= 0 || (size_t)n >= sizeof(uri) || !bc_url(text_from(uri), &host, &verified, &ignored)) continue;
  char identity[64];
  const strview key = bc_identity(band, yyjson_get_uint(yyjson_obj_get(track, "track_id")), identity);
  if(!key.size) continue;
  media_result status = public_add_track(builder, text_from("bandcamp"), key, verified, json_field(track, "title"), author, (int64_t)(seconds * 1000.0), image, (strview){});
  if(status != result_ok) return status;
 }
 return result_ok;
}
bool bc_search_parse(bc_search_item *item, const yyjson_doc *doc) {
 const yyjson_val *root = yyjson_doc_get_root(doc);
 if(yyjson_get_uint(yyjson_obj_get(root, "id")) != item->track_id || !text_is(json_field(root, "type"), "t")) return false;
 strview host, canonical;
 bool album;
 if(!bc_url(json_field(root, "bandcamp_url"), &host, &canonical, &album) || album || !text_equal(canonical, item->canonical)) return false;
 const yyjson_val *track = bc_details_track(root, item->band_id, item->track_id);
 const double seconds = yyjson_get_num(yyjson_obj_get(track, "duration"));
 const strview title = json_field(track, "title"), author = json_field(root, "tralbum_artist");
 if(!bc_details_stream(track).size || !(seconds > 0 && seconds <= 8'640'000) || !label_valid(title, 1024) || !label_valid(author, 1024)) return false;
 const int64_t duration = (int64_t)(seconds * 1000.0);
 if(duration <= 0) return false;
 item->title = title;
 item->author = author;
 item->duration = duration;
 item->artwork_id = yyjson_get_uint(yyjson_obj_get(root, "art_id"));
 return true;
}
media_result bc_search_append(results_builder *builder, const bc_search_item *item) {
 if(!item->title.size) return result_ok;
 char artwork[128], identity[64];
 const strview key = bc_identity(item->band_id, item->track_id, identity);
 return public_add_valid(builder, text_from("bandcamp"), key, item->canonical, item->title, item->author, item->duration, bc_artwork_id(item->artwork_id, artwork, sizeof(artwork)),
                         (strview){});
}
media_result bc_load(strview id, bool search, cancel_check cancelled, void *context, results_builder **out, media_error_view *error) {
 *out = nullptr;
 search = text_take(&id, "bcsearch:") || search;
 yyjson_doc *doc = nullptr;
 strview canonical = (strview){};
 bool album = false;
 uint64_t band = 0, track = 0;
 media_result status;
 if(!search && bc_parse_id(id, &band, &track)) {
  status = bc_details(band, track, nullptr, cancelled, context, &doc, error);
  if(status != result_ok) return status;
  bc_search_item item = {.band_id = band, .track_id = track, .canonical = json_field(yyjson_doc_get_root(doc), "bandcamp_url")};
  results_builder *builder = results_create(load_track);
  status = builder ? result_ok : result_oom;
  if(builder && bc_search_parse(&item, doc)) status = bc_search_append(builder, &item);
  yyjson_doc_free(doc);
  if(status == result_ok) *out = builder;
  else results_free(builder);
  return status;
 }
 status = search ? bc_search_page(id, cancelled, context, &doc, error) : bc_page(id, cancelled, context, &doc, &canonical, &album, &band, error);
 if(status != result_ok) return status;
 results_builder *builder = results_create(search ? load_search : album ? load_playlist : load_track);
 status = builder ? result_ok : result_oom;
 const yyjson_val *root = yyjson_doc_get_root(doc);
 if(status == result_ok && search) {
  status = bc_results(builder, doc, cancelled, context, error);
  doc = nullptr;
 } else if(status == result_ok) {
  if(album) {
   strview name = json_field(yyjson_obj_get(root, "current"), "title");
   char artwork[128];
   if(!public_set_list(builder, text_from("bandcamp"), canonical, canonical, name, json_field(root, "artist"), bc_artwork(root, artwork, sizeof(artwork)), collection_album,
                       yyjson_arr_size(yyjson_obj_get(root, "trackinfo"))))
    status = result_oom;
  }
  if(status == result_ok) status = bc_append(builder, root, canonical, album, band, album ? collection_max : 1);
  if(album && yyjson_arr_size(yyjson_obj_get(root, "trackinfo")) > results_count(builder)) results_set_partial(builder, true);
 }
 yyjson_doc_free(doc);
 if(status == result_ok) *out = builder;
 else results_free(builder);
 return status;
}
media_result bc_media(strview id, cancel_check cancelled, void *context, media_sink sink, void *sink_context, media_error_view *error) {
 yyjson_doc *doc = nullptr;
 uint64_t band, track;
 if(!bc_parse_id(id, &band, &track)) return error_bad_media(error, "invalid bandcamp request");
 media_result status = bc_details(band, track, nullptr, cancelled, context, &doc, error);
 if(status != result_ok) return status;
 const strview url = bc_details_stream(bc_details_track(yyjson_doc_get_root(doc), band, track));
 status = publish_mp3(text_from("bandcamp"), url, sink, sink_context, error);
 yyjson_doc_free(doc);
 return status;
}
