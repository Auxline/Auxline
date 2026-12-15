// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include <stddefer.h>
#include "api.h"
#include "links.h"
#include "../search-internal.h"
#include "internal/error.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
static once_flag sc_token_once = ONCE_FLAG_INIT;
static anonymous_token sc_token;
static void sc_token_init(void) { mtx_init(&sc_token.mutex, mtx_plain); }
media_result sc_client_id(const search_context *context, bool refresh, char *output, media_error_view *error) {
 call_once(&sc_token_once, sc_token_init);
 mtx_lock(&sc_token.mutex);
 defer mtx_unlock(&sc_token.mutex);
 if(token_copy(&sc_token, refresh, output)) return result_ok;
 HttpReply *page = nullptr;
 long code = 0;
 media_result status = search_get(context, text_from("https://soundcloud.com/"), "soundcloud.com", nullptr, 0, false, &page, &code, error);
 if(status == result_ok && code != 200) status = error_set(error, media_rejected, error_network, "soundcloud home page request failed");
 char assets[16][256];
 size_t asset_count = 0;
 const strview html = status == result_ok ? reply_text(page) : (strview){};
 for(size_t at = search_find(html, 0, "https://a-v2.sndcdn.com/assets/"); at != SIZE_MAX && asset_count < _Countof(assets);
     at = search_find(html, at + 1U, "https://a-v2.sndcdn.com/assets/")) {
  const size_t end = search_find(html, at, "\"");
  if(end != SIZE_MAX && end - at < sizeof(assets[0]) && end - at > 3 && !memcmp(html.data + end - 3U, ".js", 3)) {
   memcpy(assets[asset_count], html.data + at, end - at);
   assets[asset_count++][end - at] = '\0';
  }
 }
 reply_free(page);
 bool found = false;
 for(size_t index = asset_count; status != result_cancelled && status != result_oom && !found && index-- > 0;) {
  HttpReply *script = nullptr;
  status = search_get(context, text_from(assets[index]), "a-v2.sndcdn.com", nullptr, 0, false, &script, &code, error);
  if(status != result_ok || code != 200) {
   reply_free(script);
   continue;
  }
  const strview js = reply_text(script);
  for(size_t at = search_find(js, 0, "client_id"); at != SIZE_MAX && !found; at = search_find(js, at + 1U, "client_id")) {
   const size_t start = at + 9U;
   if(js.size - start < 35 || (js.data[start] != ':' && js.data[start] != '=') || js.data[start + 1U] != '"') continue;
   size_t size = 0;
   while(size < 33 && token_char(js.data[start + 2U + size])) ++size;
   if(size == 32 && js.data[start + 34U] == '"') {
    token_store(&sc_token, (strview){js.data + start + 2U, size}, 0, output);
    found = true;
   }
  }
  reply_free(script);
 }
 if(status == result_ok && !found) status = error_set(error, media_rejected, error_network, "soundcloud public client id was not found");
 return status;
}
media_result sc_fetch_tracks(const uint64_t *ids, size_t count, fetch_session *session, cancel_check is_cancelled, void *cancel_context, yyjson_doc **out,
                             media_error_view *error) {
 *out = nullptr;
 const search_context context = {is_cancelled, cancel_context};
 char token[token_bytes + 1U];
 for(int attempt = 0; attempt < 2; ++attempt) {
  media_result status = sc_client_id(&context, attempt != 0, token, error);
  if(status != result_ok) return status;
  char url[search_url_len];
  int n = snprintf(url, sizeof(url), "https://api-v2.soundcloud.com/tracks?client_id=%s&ids=", token);
  if(n <= 0 || (size_t)n >= sizeof(url)) return result_bad_arg;
  size_t length = (size_t)n;
  for(size_t i = 0; i < count; ++i) {
   n = snprintf(url + length, sizeof(url) - length, "%s%" PRIu64, i ? "," : "", ids[i]);
   if(n <= 0 || (size_t)n >= sizeof(url) - length) return result_bad_arg;
   length += (size_t)n;
  }
  HttpReply *body = nullptr;
  long code = 0;
  status = search_get_session(&context, session, (strview){url, length}, "api-v2.soundcloud.com", nullptr, 0, false, &body, &code, error);
  if(status == result_ok && code == 200) *out = json_parse(reply_text(body));
  reply_free(body);
  if(status != result_ok) return status;
  if(*out && yyjson_is_arr(yyjson_doc_get_root(*out))) return result_ok;
  yyjson_doc_free(*out);
  *out = nullptr;
  if(code != 401 && code != 403) break;
 }
 return error_set(error, media_rejected, error_network, "soundcloud collection track request failed");
}
bool sc_playable(yyjson_val *policy) { return yyjson_equals_strn(policy, "ALLOW", 5) || yyjson_equals_strn(policy, "MONETIZE", 8); }
media_result sc_media(strview id, fetch_session *session, cancel_check is_cancelled, void *cancel_context, media_sink sink, void *sink_context, media_error_view *error) {
 if(!sc_urn_valid(id)) return error_bad_media(error, "invalid soundcloud request");
 uint64_t numeric_id;
 const size_t prefix = sizeof("soundcloud:tracks:") - 1;
 if(!ascii_uint(id.data + prefix, id.size - prefix, 10, UINT64_MAX, &numeric_id)) return error_bad_media(error, "invalid soundcloud request");
 yyjson_doc *document = nullptr;
 media_result status = sc_fetch_tracks(&numeric_id, 1, session, is_cancelled, cancel_context, &document, error);
 if(status != result_ok) return status;
 yyjson_val *track = yyjson_arr_get(yyjson_doc_get_root(document), 0);
 yyjson_val *transcodings = yyjson_obj_get(yyjson_obj_get(track, "media"), "transcodings");
 strview selected = {};
 unsigned quality = 0;
 if(yyjson_equals_strn(yyjson_obj_get(track, "urn"), id.data, id.size) && yyjson_equals_strn(yyjson_obj_get(track, "sharing"), "public", 6) &&
    sc_playable(yyjson_obj_get(track, "policy"))) {
  for(size_t i = 0; i < yyjson_arr_size(transcodings); ++i) {
   yyjson_val *item = yyjson_arr_get(transcodings, i);
   yyjson_val *format = yyjson_obj_get(item, "format");
   yyjson_val *preset = yyjson_obj_get(item, "preset");
   const unsigned rank = yyjson_equals_strn(preset, "aac_160k", 8) ? 2 : yyjson_equals_strn(preset, "aac_96k", 7) ? 1 : 0;
   strview url;
   if(rank <= quality || !yyjson_is_false(yyjson_obj_get(item, "snipped")) || !yyjson_equals_strn(yyjson_obj_get(format, "protocol"), "hls", 3) ||
      !yyjson_equals_strn(yyjson_obj_get(format, "mime_type"), "audio/mp4; codecs=\"mp4a.40.2\"", sizeof("audio/mp4; codecs=\"mp4a.40.2\"") - 1U) ||
      !json_string_view(yyjson_obj_get(item, "url"), &url) || !search_https_url(url, "https://api-v2.soundcloud.com/media/"))
    continue;
   selected = url;
   quality = rank;
  }
 }
 char endpoint[search_url_len];
 const size_t endpoint_size = selected.size;
 if(endpoint_size) memcpy(endpoint, selected.data, endpoint_size);
 yyjson_doc_free(document);
 if(!endpoint_size) return error_set(error, media_unsupported, error_no_source, "soundcloud public aac stream unavailable");
 const search_context context = {is_cancelled, cancel_context};
 char token[token_bytes + 1U];
 for(unsigned attempt = 0; attempt < 2; ++attempt) {
  status = sc_client_id(&context, attempt != 0, token, error);
  if(status != result_ok) return status;
  size_t length = endpoint_size;
  const char *separator = memchr(endpoint, '?', endpoint_size) ? "&client_id=" : "?client_id=";
  if(!search_append(endpoint, sizeof(endpoint), &length, separator, strlen(separator)) || !search_append(endpoint, sizeof(endpoint), &length, token, strlen(token)))
   return error_bad_media(error, "soundcloud media endpoint too long");
  HttpReply *body = nullptr;
  long code = 0;
  status = search_get_session(&context, session, (strview){endpoint, length}, "api-v2.soundcloud.com", nullptr, 0, false, &body, &code, error);
  if(status != result_ok) return status;
  if(code == 200) {
   document = json_parse(reply_text(body));
   reply_free(body);
   strview manifest;
   if(json_string_view(yyjson_obj_get(yyjson_doc_get_root(document), "url"), &manifest) && search_https_url(manifest, "https://playback.media-streaming.soundcloud.cloud/")) {
    const ref_view media = {.flags = has_mime | media_has_codec,
                            .url = manifest,
                            .mime_type = text_from("application/vnd.apple.mpegurl"),
                            .codec = text_from("mp4a.40.2"),
                            .source_name = text_from("soundcloud")};
    status = sink(sink_context, &media) ? result_ok : result_oom;
   } else {
    status = error_bad_media(error, "invalid soundcloud response");
   }
   yyjson_doc_free(document);
   return status;
  }
  reply_free(body);
  if(code != 401 && code != 403) break;
 }
 return error_set(error, media_rejected, error_network, "soundcloud stream request failed");
}
