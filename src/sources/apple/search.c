// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "clock.h"
#include "../search-internal.h"
#include "internal/error.h"
#include "../json.h"
#include "parser.h"
#include "internal/url.h"
#include <stddefer.h>
#include <stdckdint.h>
#include <stdint.h>
#include <string.h>
static inline bool url_chars_ok(strview value) { return value.data && url_text_ok(value, false) && escapesok(value.data, value.size); }
static inline bool valid_id(strview id) {
 if(!id.size) return false;
 for(size_t index = 0; index < id.size; ++index) {
  if(!ascii_digit((unsigned char)id.data[index])) return false;
 }
 return true;
}
static bool playlist_id_ok(strview id) {
 if(id.size <= 3 || memcmp(id.data, "pl.", 3)) return false;
 for(size_t index = 3; index < id.size; ++index) {
  const unsigned char character = (unsigned char)id.data[index];
  if(!ascii_alnum(character) && character != '-' && character != '_') return false;
 }
 return true;
}
bool apple_item(strview identifier, apple_resource *resource) {
 *resource = (typeof(*resource)){};
 strview query = identifier;
 if(!url_chars_ok(query) || !text_take_ci(&query, "https://")) return false;
 const strview host = text_split(&query, '/');
 if(!query.data || !ondomain(host.data, host.size, "music.apple.com", 15)) return false;
 strview parts = text_split(&query, '?');
 if(parts.size && parts.data[parts.size - 1] == '/') --parts.size;
 const strview storefront = text_split(&parts, '/');
 if(storefront.size != 2 || storefront.data[0] < 'a' || storefront.data[0] > 'z' || storefront.data[1] < 'a' || storefront.data[1] > 'z') return false;
 const strview type = text_split(&parts, '/');
 if(!parts.data) return false;
 const strview slug = text_split(&parts, '/');
 if(parts.data && (!slug.size || text_is(slug, ".") || text_is(slug, ".."))) return false;
 strview resource_id = parts.data ? parts : slug;
 uint32_t kind = text_is(type, "song") ? apple_song : text_is(type, "album") ? apple_album : text_is(type, "playlist") ? apple_playlist : 0;
 if(!kind || !(kind == apple_playlist ? playlist_id_ok(resource_id) : valid_id(resource_id))) return false;
 strview selected = {};
 while(query.size) {
  strview field = text_split(&query, '&');
  const strview key = text_split(&field, '=');
  if(memchr(key.data, '%', key.size)) return false;
  if(!text_is(key, "i")) continue;
  if(selected.data || !field.data || !valid_id(field)) return false;
  selected = field;
 }
 if(selected.data) {
  if(kind == apple_album) {
   kind = apple_song;
   resource_id = selected;
  } else if(kind == apple_playlist || !text_equal(selected, resource_id)) return false;
 }
 *resource = (apple_resource){.kind = kind, .storefront = storefront, .identifier = resource_id};
 return true;
}
static once_flag apple_token_once = ONCE_FLAG_INIT;
static anonymous_token apple_token;
static void apple_token_init(void) { mtx_init(&apple_token.mutex, mtx_plain); }
static bool base64url_exp(strview payload, int64_t *exp) {
 static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
 char decoded[2048];
 size_t length = 0;
 uint32_t bits = 0;
 int count = 0;
 for(size_t index = 0; index < payload.size; ++index) {
  const char *position = memchr(alphabet, payload.data[index], 64);
  if(!position) return false;
  bits = (bits << 6U) | (uint32_t)(position - alphabet);
  count += 6;
  if(count >= 8) {
   count -= 8;
   if(length + 1U >= sizeof(decoded)) return false;
   decoded[length++] = (char)((bits >> (uint32_t)count) & 0xFFU);
  }
 }
 const strview json = {decoded, length};
 const size_t at = search_find(json, 0, "\"exp\":");
 if(at == SIZE_MAX) return false;
 int64_t value = 0;
 size_t index = at + 6U;
 for(; index < length && ascii_digit((unsigned char)decoded[index]); ++index)
  if(ckd_mul(&value, value, 10) || ckd_add(&value, value, decoded[index] - '0')) return false;
 return index > at + 6U && !ckd_mul(exp, value, 1000);
}
media_result appletoken(const search_context *context, bool refresh, char *output, media_error_view *error) {
 call_once(&apple_token_once, apple_token_init);
 mtx_lock(&apple_token.mutex);
 defer mtx_unlock(&apple_token.mutex);
 if(token_copy(&apple_token, refresh, output)) return result_ok;
 fetch_session session = {};
 httpreply *page = nullptr;
 long code = 0;
 media_result status = search_get_session(context, &session, text_from("https://music.apple.com/us/new"), nullptr, 0, &page, &code, error);
 if(status == result_ok && code != 200) status = error_set(error, media_rejected, error_network, "apple music page request failed");
 char script_url[search_url_len] = "https://music.apple.com";
 size_t script_length = strlen(script_url);
 if(status == result_ok) {
  const strview html = reply_text(page);
  const size_t at = search_find(html, 0, "/assets/index");
  const size_t end = at == SIZE_MAX ? SIZE_MAX : search_find(html, at, "\"");
  if(end == SIZE_MAX || end - at < 4 || memcmp(html.data + end - 3U, ".js", 3) || !search_append(script_url, sizeof(script_url), &script_length, html.data + at, end - at))
   status = error_set(error, media_rejected, error_network, "apple music web player script was not found");
 }
 reply_free(page);
 bool found = false;
 if(status == result_ok) {
  httpreply *script = nullptr;
  status = search_get_session(context, &session, (strview){script_url, script_length}, nullptr, 0, &script, &code, error);
  const strview js = status == result_ok && code == 200 ? reply_text(script) : (strview){};
  for(size_t at = search_find(js, 0, "eyJ"); at != SIZE_MAX && !found; at = search_find(js, at + 1U, "eyJ")) {
   size_t end = at, dots = 0, payload_start = 0, payload_end = 0;
   while(end < js.size && (token_char(js.data[end]) || js.data[end] == '.') && end - at <= token_bytes) {
    if(js.data[end] == '.') {
     ++dots;
     if(dots == 1) payload_start = end + 1U;
     else if(dots == 2) payload_end = end;
    }
    ++end;
   }
   int64_t exp = 0;
   if(dots == 2 && end - at >= 100 && end - at <= token_bytes && payload_end > payload_start &&
      base64url_exp((strview){js.data + payload_start, payload_end - payload_start}, &exp) && exp > wall_ms()) {
    token_store(&apple_token, (strview){js.data + at, end - at}, exp, output);
    found = true;
   }
  }
  reply_free(script);
 }
 fetch_close(&session);
 if(status == result_ok && !found) status = error_set(error, media_rejected, error_network, "apple music anonymous token was not found");
 return status;
}
strview apple_artwork(yyjson_val *attributes, char buffer[static search_url_len]) {
 const strview artwork = json_field(yyjson_obj_get(attributes, "artwork"), "url");
 const size_t at = search_find(artwork, 0, "{w}x{h}");
 size_t size = 0;
 if(at == SIZE_MAX || !search_append(buffer, search_url_len, &size, artwork.data, at) || !search_append(buffer, search_url_len, &size, "600x600", 7) ||
    !search_append(buffer, search_url_len, &size, artwork.data + at + 7U, artwork.size - at - 7U))
  return (strview){};
 return (strview){buffer, size};
}
bool apple_track(results_builder *builder, yyjson_val *item) {
 yyjson_val *attributes = yyjson_obj_get(item, "attributes");
 strview id, title, author, uri;
 int64_t length = 0;
 char isrc[13], artwork_url[search_url_len];
 if(!json_string_view(yyjson_obj_get(item, "id"), &id) || !valid_id(id) || !search_label(yyjson_obj_get(attributes, "name"), &title) ||
    !search_label(yyjson_obj_get(attributes, "artistName"), &author) || !json_integer(yyjson_obj_get(attributes, "durationInMillis"), 1, INT64_MAX, &length) ||
    !json_string_view(yyjson_obj_get(attributes, "url"), &uri))
  return true;
 trackref track = track_base("applemusic", id, title, author, length);
 track.uri = uri;
 search_set_artwork(&track, apple_artwork(attributes, artwork_url));
 search_set_isrc(&track, yyjson_obj_get(attributes, "isrc"), isrc);
 return addtrack(builder, &track);
}
