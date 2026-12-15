// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "formats.h"
#include "log/log.h"
#include "oauth.h"
#include "player-api.h"
#include "route.h"
#include "webcurl.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
static const struct {
 const char *name;
 const char *version;
 const char *agent;
} tv_clients[] = {
[youtube_tv] = {"TVHTML5", "5.20260707", "Mozilla/5.0 (ChromiumStylePlatform) Cobalt/Version"},
[youtube_cast] = {"TVHTML5_CAST", "7.20190924",
                  "Mozilla/5.0 (Linux; Android) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/145.0.0.0 Safari/537.36 "
                  "CrKey/1.54.248666"},
};
static media_result fetch_tv(sources_host *host, const char *url, strview payload, strview agent, const strview *headers, size_t header_count, strview *body, HttpReply **owner,
                             media_error_view *error) {
 const strview json = text_from("Content-Type: application/json");
 const sources_http request = {.url = text_from(url),
                               .user_agent = agent,
                               .body = payload,
                               .headers = header_count ? headers : &json,
                               .header_count = header_count   ? header_count
                                               : payload.size ? 1
                                                              : 0};
 return sources_get(host, &request, body, owner, error);
}
static bool player_path(strview body, char path[256]) {
 const char *p = memmem(body.data, body.size, "\"jsUrl\":\"", sizeof("\"jsUrl\":\"") - 1);
 if(!p) return false;
 const char *end = body.data + body.size;
 p += sizeof("\"jsUrl\":\"") - 1;
 const char *quote = memchr(p, '"', (size_t)(end - p));
 const size_t n = quote ? (size_t)(quote - p) : 0;
 if(n < 19 || memcmp(p, "/s/player/", 10)) return false;
 size_t id = 10;
 while(id < n && ascii_alnum((unsigned char)p[id])) ++id;
 if(id == 10 || id >= n || p[id] != '/' || id - 10 > 64) return false;
 snprintf(path, 256, "/s/player/%.*s/player_ias_tcl.vflset/en_US/base.js", (int)(id - 10), p + 10);
 return true;
}
static bool parameter(strview form, const char *key, char *buf, size_t max, strview *value) {
 const size_t k = strlen(key);
 for(size_t i = 0; i < form.size;) {
  size_t end = i;
  while(end < form.size && form.data[end] != '&') ++end;
  if(end - i > k && form.data[i + k] == '=' && !memcmp(form.data + i, key, k)) return route_decode_param((strview){form.data + i + k + 1, end - i - k - 1}, buf, max, value);
  i = end + 1;
 }
 return false;
}
media_result yt_cast_resolve(sources_host *host, strview form, strview direct, strview player_url, yyjson_doc **resolved, media_error_view *error) {
 char url_buf[8192], sig_buf[512], key_buf[32];
 strview url = direct, sig = {}, key = text_from("sig");
 *resolved = nullptr;
 if(form.size && (!parameter(form, "url", url_buf, sizeof(url_buf), &url) || !parameter(form, "s", sig_buf, sizeof(sig_buf), &sig) || !sig.size))
  return error_bad_media(error, "invalid youtube response");
 strview provided_key = {};
 if(form.size && parameter(form, "sp", key_buf, sizeof(key_buf), &provided_key) && provided_key.size) key = provided_key;
 yyjson_mut_doc *payload = yyjson_mut_doc_new(nullptr);
 yyjson_mut_val *object = yyjson_mut_obj(payload);
 yyjson_mut_doc_set_root(payload, object);
 size_t length = 0;
 char *json =
 yyjson_mut_obj_add_strn(payload, object, "stream_url", url.data, url.size) && yyjson_mut_obj_add_strn(payload, object, "player_url", player_url.data, player_url.size) &&
 (!sig.size ||
  (yyjson_mut_obj_add_strn(payload, object, "encrypted_signature", sig.data, sig.size) && yyjson_mut_obj_add_strn(payload, object, "signature_key", key.data, key.size)))
 ? yyjson_mut_write(payload, 0, &length)
 : nullptr;
 yyjson_mut_doc_free(payload);
 if(!json) return error_oom(error);
 strview body = {};
 HttpReply *owner = nullptr;
 const int64_t started = webcurl_now_ms();
 const media_result status = fetch_tv(host, "https://cipher.kikkia.dev/resolve_url", (strview){json, length}, (strview){}, nullptr, 0, &body, &owner, error);
 if(status != result_ok) log_line(log_debug, "youtube", "cipher · url · failed · %s", log_ms(webcurl_now_ms() - started).text);
 free(json);
 if(status != result_ok) return status;
 *resolved = yyjson_read(body.data, body.size, 0);
 reply_free(owner);
 return *resolved ? result_ok : error_bad_media(error, "invalid cipher response");
}
static uint64_t sig_timestamp(yyjson_val *value) {
 if(yyjson_is_uint(value)) return yyjson_get_uint(value);
 const strview digits = json_text(value);
 uint64_t timestamp;
 return ascii_uint(digits.data, digits.size, 10, UINT64_MAX, &timestamp) ? timestamp : 0;
}
media_result yt_tv_media(sources_host *host, strview id, youtube_client client, strview rendition, media_error_view *error) {
 char authorization[yt_auth_cap] = "";
 media_result status = client == youtube_tv ? yt_authorization(authorization, error) : result_ok;
 if(status != result_ok) return status;
 char url[512], path[256], script[sizeof("https://www.youtube.com") + sizeof(path)];
 snprintf(url, sizeof(url), "https://www.youtube.com/embed/%.*s", (int)id.size, id.data);
 strview body = {};
 HttpReply *owner = nullptr;
 status = fetch_tv(host, url, (strview){}, (strview){}, nullptr, 0, &body, &owner, error);
 if(status != result_ok) return status;
 const bool has_script = player_path(body, path);
 reply_free(owner);
 if(!has_script) return error_set(error, media_unsupported, error_no_source, "youtube embed player unavailable");
 snprintf(script, sizeof(script), "https://www.youtube.com%s", path);
 char sts_payload[sizeof(script) + 32];
 const int sts_length = snprintf(sts_payload, sizeof(sts_payload), "{\"player_url\":\"%s\"}", script);
 const int64_t started = webcurl_now_ms();
 status = fetch_tv(host, "https://cipher.kikkia.dev/get_sts", (strview){sts_payload, (size_t)sts_length}, (strview){}, nullptr, 0, &body, &owner, error);
 uint64_t timestamp = 0;
 if(status == result_ok) {
  yyjson_doc *sts_doc = yyjson_read(body.data, body.size, 0);
  reply_free(owner);
  timestamp = sig_timestamp(yyjson_obj_get(yyjson_doc_get_root(sts_doc), "sts"));
  yyjson_doc_free(sts_doc);
 }
 if(!timestamp) log_line(log_debug, "youtube", "cipher · sts · failed · %s", log_ms(webcurl_now_ms() - started).text);
 if(status != result_ok) return status;
 if(!timestamp) return error_set(error, media_unsupported, error_no_source, "youtube player timestamp unavailable");
 char payload[1024];
 const int n = snprintf(payload, sizeof(payload),
                        "{\"videoId\":\"%.*s\",\"playbackContext\":{\"contentPlaybackContext\":{"
                        "\"signatureTimestamp\":%" PRIu64 "}},\"context\":{\"client\":{\"clientName\":\"%s\","
                        "\"clientVersion\":\"%s\",\"userAgent\":\"%s\",\"hl\":\"en\",\"gl\":\"US\"},"
                        "\"user\":{\"lockedSafetyMode\":false},\"request\":{\"useSsl\":true}}}",
                        (int)id.size, id.data, timestamp, tv_clients[client].name, tv_clients[client].version, tv_clients[client].agent);
 char version[64];
 snprintf(version, sizeof(version), "X-YouTube-Client-Version: %s", tv_clients[client].version);
 const strview headers[] = {text_from("Content-Type: application/json"), text_from("X-YouTube-Client-Name: 7"), text_from(version), text_from(authorization)};
 status = fetch_tv(host, "https://www.youtube.com/youtubei/v1/player?prettyPrint=false", (strview){payload, (size_t)n}, text_from(tv_clients[client].agent), headers,
                   authorization[0] ? 4 : 3, &body, &owner, error);
 if(status != result_ok) return status;
 yyjson_doc *doc = yyjson_read(body.data, body.size, 0);
 reply_free(owner);
 yyjson_val *root = yyjson_doc_get_root(doc);
 if(text_is(json_field(yyjson_obj_get(root, "playabilityStatus"), "status"), "OK")) status = yt_cast_select(host, root, text_from(script), rendition, error);
 else status = error_set(error, media_rejected, access_err, "youtube tv player denied");
 yyjson_doc_free(doc);
 return status;
}
