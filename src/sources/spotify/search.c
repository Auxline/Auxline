// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "clock.h"
#include <stddefer.h>
#include "../search-internal.h"
#include "catalog-limits.h"
#include "internal/error.h"
#include <stdckdint.h>
#include <yyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static once_flag spotify_tokens_once = ONCE_FLAG_INIT;
static anonymous_token spotify_token;
static anonymous_token spotify_hash;
static void spotify_tokens_init(void) {
 mtx_init(&spotify_token.mutex, mtx_plain);
 mtx_init(&spotify_hash.mutex, mtx_plain);
}
static media_result spotify_token_get(const search_context *context, bool refresh, char *output, media_error_view *error) {
 call_once(&spotify_tokens_once, spotify_tokens_init);
 mtx_lock(&spotify_token.mutex);
 defer mtx_unlock(&spotify_token.mutex);
 if(token_copy(&spotify_token, refresh, output)) return result_ok;
 HttpReply *page = nullptr;
 long code = 0;
 media_result status = search_get(context, text_from("https://open.spotify.com/embed/track/4cOdK2wGLETKBW3PvgPWqT"), "open.spotify.com", nullptr, 0, false, &page, &code, error);
 bool found = false;
 if(status == result_ok && code == 200) {
  const strview html = reply_text(page);
  const size_t at = search_find(html, 0, "\"accessToken\":\"");
  const size_t start = at == SIZE_MAX ? SIZE_MAX : at + 15U;
  size_t end = start;
  while(end != SIZE_MAX && end < html.size && end - start <= token_bytes && token_char(html.data[end])) ++end;
  const size_t expiry = search_find(html, 0, "\"accessTokenExpirationTimestampMs\":");
  int64_t expires = 0;
  for(size_t index = expiry == SIZE_MAX ? html.size : expiry + 35U; index < html.size && ascii_digit((unsigned char)html.data[index]); ++index)
   if(ckd_mul(&expires, expires, 10) || ckd_add(&expires, expires, html.data[index] - '0')) expires = 0;
  if(start != SIZE_MAX && end < html.size && html.data[end] == '"' && end - start >= 32 && end - start <= token_bytes && expires > wall_ms()) {
   token_store(&spotify_token, (strview){html.data + start, end - start}, expires, output);
   found = true;
  }
 }
 reply_free(page);
 if(status == result_ok && !found) status = error_set(error, media_rejected, error_network, "spotify anonymous token was not found");
 return status;
}
static bool spotify_gid(strview id, char hex[33]) {
 static const char alphabet[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
 static const char digits[] = "0123456789abcdef";
 if(id.size != 22) return false;
 unsigned char bytes[16] = {};
 for(size_t i = 0; i < id.size; ++i) {
  const char *digit = memchr(alphabet, id.data[i], 62);
  if(!digit) return false;
  unsigned carry = (unsigned)(digit - alphabet);
  for(size_t j = sizeof(bytes); j-- > 0;) {
   carry += 62U * bytes[j];
   bytes[j] = (unsigned char)carry;
   carry >>= 8;
  }
  if(carry) return false;
 }
 for(size_t i = 0; i < sizeof(bytes); ++i) {
  hex[2U * i] = digits[bytes[i] >> 4U];
  hex[2U * i + 1U] = digits[bytes[i] & 15U];
 }
 hex[32] = 0;
 return true;
}
static bool hex_run(strview text, size_t at, size_t length) {
 if(at > text.size || text.size - at < length) return false;
 for(size_t i = 0; i < length; ++i) {
  const char c = text.data[at + i];
  if(!((ascii_digit((unsigned char)c)) || (c >= 'a' && c <= 'f'))) return false;
 }
 return true;
}
static media_result hash_get(const search_context *context, bool refresh, char *output, media_error_view *error) {
 call_once(&spotify_tokens_once, spotify_tokens_init);
 mtx_lock(&spotify_hash.mutex);
 defer mtx_unlock(&spotify_hash.mutex);
 if(token_copy(&spotify_hash, refresh, output)) return result_ok;
 HttpReply *page = nullptr, *player = nullptr;
 long code = 0;
 char url[search_url_len];
 size_t url_length = 0;
 media_result status = search_get(context, text_from("https://open.spotify.com/"), "open.spotify.com", nullptr, 0, false, &page, &code, error);
 if(status == result_ok) {
  const strview html = code == 200 ? reply_text(page) : (strview){};
  for(size_t at = 0; !url_length; ++at) {
   at = search_find(html, at, "https://open.spotifycdn.com/cdn/build/web-player/web-player.");
   if(at == SIZE_MAX) break;
   const size_t end = search_find(html, at, "\"");
   if(end != SIZE_MAX && !memcmp(html.data + end - 3U, ".js", 3)) (void)search_append(url, sizeof(url), &url_length, html.data + at, end - at);
  }
  if(!url_length) status = error_set(error, media_rejected, error_network, "spotify web player script was not found");
 }
 reply_free(page);
 bool found = false;
 if(status == result_ok) status = search_get(context, (strview){url, url_length}, "open.spotifycdn.com", nullptr, 0, true, &player, &code, error);
 const strview js = status == result_ok && code == 200 ? reply_text(player) : (strview){};
 const size_t name = search_find(js, 0, ":\"xpui-routes-search\"");
 size_t id_start = name;
 while(id_start != SIZE_MAX && id_start > 0 && js.data[id_start - 1U] >= '0' && js.data[id_start - 1U] <= '9') --id_start;
 char chunk_id[16] = {};
 if(name != SIZE_MAX && name > id_start && name - id_start < sizeof(chunk_id) - 2U) {
  memcpy(chunk_id, js.data + id_start, name - id_start);
  chunk_id[name - id_start] = ':';
 }
 for(size_t at = chunk_id[0] ? search_find(js, 0, chunk_id) : SIZE_MAX; status == result_ok && !found && at != SIZE_MAX; at = search_find(js, at + 1U, chunk_id)) {
  const size_t hash_at = at + strlen(chunk_id) + 1U;
  if((at && js.data[at - 1U] >= '0' && js.data[at - 1U] <= '9') || hash_at >= js.size || js.data[hash_at - 1U] != '"' || !hex_run(js, hash_at, 8) || js.size - hash_at < 9 ||
     js.data[hash_at + 8U] != '"')
   continue;
  size_t chunk_length = 0;
  char chunk[search_url_len];
  if(!search_append(chunk, sizeof(chunk), &chunk_length, "https://open.spotifycdn.com/cdn/build/web-player/xpui-routes-search.",
                    sizeof("https://open.spotifycdn.com/cdn/build/web-player/xpui-routes-search.") - 1U) ||
     !search_append(chunk, sizeof(chunk), &chunk_length, js.data + hash_at, 8) || !search_append(chunk, sizeof(chunk), &chunk_length, ".js", 3))
   continue;
  HttpReply *script = nullptr;
  long chunk_code = 0;
  media_error_view ignored = {};
  if(search_get(context, (strview){chunk, chunk_length}, "open.spotifycdn.com", nullptr, 0, false, &script, &chunk_code, &ignored) == result_ok && chunk_code == 200) {
   const strview search_js = reply_text(script);
   const size_t query = search_find(search_js, 0, "\"searchTracks\",\"query\",\"");
   if(query != SIZE_MAX && hex_run(search_js, query + 24U, 64)) {
    token_store(&spotify_hash, (strview){search_js.data + query + 24U, 64}, 0, output);
    found = true;
   }
  }
  reply_free(script);
 }
 reply_free(player);
 if(status == result_ok && !found) status = error_set(error, media_rejected, error_network, "spotify search query hash was not found");
 return status;
}
static bool spotify_track(results_builder *builder, yyjson_val *item) {
 strview id, title, artwork;
 int64_t length = 0;
 char authors[1024UL + 1U], uri[64], gid[33];
 size_t author_length = 0, uri_length = 0;
 yyjson_val *artists = yyjson_obj_get(yyjson_obj_get(item, "artists"), "items");
 if(!yyjson_equals_strn(yyjson_obj_get(item, "__typename"), "Track", 5) || !json_string_view(yyjson_obj_get(item, "id"), &id) || !spotify_gid(id, gid) ||
    !search_label(yyjson_obj_get(item, "name"), &title) || !json_integer(yyjson_obj_get(yyjson_obj_get(item, "duration"), "totalMilliseconds"), 1, INT64_C(8'640'000'000), &length))
  return true;
 for(size_t i = 0; i < yyjson_arr_size(artists); ++i) {
  strview name;
  if(!search_label(yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(artists, i), "profile"), "name"), &name) ||
     (author_length && !search_append(authors, sizeof(authors), &author_length, ", ", 2)) || !search_append(authors, sizeof(authors), &author_length, name.data, name.size))
   break;
 }
 if(!author_length || !search_append(uri, sizeof(uri), &uri_length, "https://open.spotify.com/track/", 31) || !search_append(uri, sizeof(uri), &uri_length, id.data, id.size))
  return true;
 trackref track = track_base("spotify", id, title, (strview){authors, author_length}, length);
 track.uri = (strview){uri, uri_length};
 yyjson_val *images = yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(item, "albumOfTrack"), "coverArt"), "sources");
 if(yyjson_arr_size(images) && json_string_view(yyjson_obj_get(yyjson_arr_get(images, 0), "url"), &artwork)) search_set_artwork(&track, artwork, "https://i.scdn.co/");
 return results_add_track(builder, &track);
}
media_result spotify_search(const search_context *context, strview query, results_builder **out, media_error_view *error) {
 yyjson_mut_doc *json = yyjson_mut_doc_new(nullptr);
 yyjson_mut_val *term = json ? yyjson_mut_strn(json, query.data, query.size) : nullptr;
 if(term) yyjson_mut_doc_set_root(json, term);
 char *quoted = term ? yyjson_mut_write(json, 0, nullptr) : nullptr;
 yyjson_mut_doc_free(json);
 if(!quoted) return result_oom;
 char token[token_bytes + 1U], header[token_bytes + 32U], hash[65], payload[4096];
 strview headers[] = {{}, text_from("Accept: application/json"), text_from("Content-Type: application/json")};
 HttpReply *body = nullptr;
 media_result status = result_ok;
 long code = 0;
 bool refresh_token = false, refresh_hash = false, token_refreshed = false, hash_refreshed = false;
 for(unsigned attempt = 0; attempt < 3; ++attempt) {
  reply_free(body);
  body = nullptr;
  status = spotify_token_get(context, refresh_token, token, error);
  if(status == result_ok) status = hash_get(context, refresh_hash, hash, error);
  if(status != result_ok) break;
  token_refreshed |= refresh_token;
  hash_refreshed |= refresh_hash;
  refresh_token = refresh_hash = false;
  const int header_size = snprintf(header, sizeof(header), "Authorization: Bearer %s", token);
  const int n = snprintf(payload, sizeof(payload),
                         "{\"operationName\":\"searchTracks\",\"variables\":{\"searchTerm\":%s,\"offset\":0,\"limit\":%zu,"
                         "\"numberOfTopResults\":3,\"includeAudiobooks\":true,\"includePreReleases\":false},"
                         "\"extensions\":{\"persistedQuery\":{\"version\":1,\"sha256Hash\":\"%s\"}}}",
                         quoted, search_max, hash);
  if(header_size <= 0 || (size_t)header_size >= sizeof(header) || n <= 0 || (size_t)n >= sizeof(payload)) {
   status = error_bad_media(error, "invalid spotify request");
   break;
  }
  headers[0] = (strview){header, (size_t)header_size};
  const fetch_request request = {.url = text_from("https://api-partner.spotify.com/pathfinder/v2/query"),
                                 .allowed_host = text_from("api-partner.spotify.com"),
                                 .headers = headers,
                                 .header_count = _Countof(headers),
                                 .body = {payload, (size_t)n},
                                 .response_limit = 4U * 1024U * 1024U,
                                 .method = fetch_post,
                                 .is_cancelled = context->is_cancelled,
                                 .cancel_context = context->cancel_context};
  status = sources_fetch(&request, &body, &code, error);
  if(status != result_ok) break;
  if((code == 401 || code == 403) && !token_refreshed) refresh_token = true;
  else if(code == 412 && !hash_refreshed) refresh_hash = true;
  else break;
 }
 free(quoted);
 yyjson_doc *doc = nullptr;
 results_builder *builder = nullptr;
 if(status == result_ok && code != 200) status = error_set(error, media_rejected, error_network, "spotify search request failed");
 if(status == result_ok) {
  doc = json_parse(reply_text(body));
  yyjson_val *items = yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(doc), "data"), "searchV2"), "tracksV2"), "items");
  if(!doc || !yyjson_is_arr(items)) status = error_bad_media(error, "invalid spotify response");
  else {
   size_t count = yyjson_arr_size(items);
   if(count > search_max) count = search_max;
   builder = results_create(load_search);
   for(size_t i = 0; builder && i < count; ++i)
    if(!spotify_track(builder, yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(items, i), "item"), "data"))) {
     results_free(builder);
     builder = nullptr;
    }
   if(!builder) status = result_oom;
  }
 }
 yyjson_doc_free(doc);
 reply_free(body);
 *out = builder;
 return status;
}
