// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "clock.h"
#include <stddefer.h>
#include "../search-internal.h"
#include "internal/error.h"
#include "../json.h"
#include <stdckdint.h>
#include <stdint.h>
#include <string.h>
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
media_result search_apple_token(const search_context *context, bool refresh, char *output, media_error_view *error) {
 call_once(&apple_token_once, apple_token_init);
 mtx_lock(&apple_token.mutex);
 defer mtx_unlock(&apple_token.mutex);
 if(token_copy(&apple_token, refresh, output)) return result_ok;
 fetch_session session = {};
 HttpReply *page = nullptr;
 long code = 0;
 media_result status = search_get_session(context, &session, text_from("https://music.apple.com/us/new"), "music.apple.com", nullptr, 0, true, &page, &code, error);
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
  HttpReply *script = nullptr;
  status = search_get_session(context, &session, (strview){script_url, script_length}, "music.apple.com", nullptr, 0, true, &script, &code, error);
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
 if(!json_string_view(yyjson_obj_get(item, "id"), &id) || !id.size || !search_label(yyjson_obj_get(attributes, "name"), &title) ||
    !search_label(yyjson_obj_get(attributes, "artistName"), &author) || !json_integer(yyjson_obj_get(attributes, "durationInMillis"), 1, INT64_C(8'640'000'000), &length) ||
    !json_string_view(yyjson_obj_get(attributes, "url"), &uri) || !search_https_url(uri, "https://music.apple.com/"))
  return true;
 for(size_t index = 0; index < id.size; ++index)
  if(id.data[index] < '0' || id.data[index] > '9') return true;
 trackref track = track_base("applemusic", id, title, author, length);
 track.uri = uri;
 search_set_artwork(&track, apple_artwork(attributes, artwork_url), "https://");
 search_set_isrc(&track, yyjson_obj_get(attributes, "isrc"), isrc);
 return results_add_track(builder, &track);
}
