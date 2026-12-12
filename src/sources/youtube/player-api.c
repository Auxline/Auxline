// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "player-api.h"
#include "formats.h"
#include "log/log.h"
#include "oauth.h"
#include "shared.h"
#include "embedded-json.h"
#include "webcurl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static constexpr size_t visitor_cap = 4001;
static constexpr char player_agent[] = "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, "
                                       "like Gecko) Version/26.0 Safari/605.1.15";
static once_flag visitor_once = ONCE_FLAG_INIT;
static mtx_t visitor_mutex;
static int64_t visitor_until;
static char visitor_cache[visitor_cap];
static size_t visitor_size;
static size_t visitor_uses;
static uint64_t visitor_gen;
static thread_local uint64_t visitor_used_gen;
static void visitor_init(void) { mtx_init(&visitor_mutex, mtx_plain); }
static bool visitor_copy(char value[visitor_cap]) {
 call_once(&visitor_once, visitor_init);
 mtx_lock(&visitor_mutex);
 const int64_t now = webcurl_now_ms();
 const bool valid = now >= 0 && now < visitor_until && visitor_uses < 500;
 if(valid) {
  memcpy(value, visitor_cache, visitor_size);
  ++visitor_uses;
  visitor_used_gen = visitor_gen;
 }
 mtx_unlock(&visitor_mutex);
 return valid;
}
static void visitor_invalidate(void) {
 mtx_lock(&visitor_mutex);
 if(visitor_used_gen == visitor_gen) visitor_until = 0;
 mtx_unlock(&visitor_mutex);
}
static void visitor_update(strview value) {
 mtx_lock(&visitor_mutex);
 const int64_t now = webcurl_now_ms();
 visitor_used_gen = 0;
 if(now >= visitor_until || visitor_uses >= 500) {
  memcpy(visitor_cache, value.data, value.size);
  visitor_cache[value.size] = 0;
  visitor_size = value.size + 1;
  visitor_until = now + 60000L;
  visitor_uses = 1;
  visitor_used_gen = ++visitor_gen;
 }
 mtx_unlock(&visitor_mutex);
}
static media_result visitor(sources_host *host, char value[visitor_cap], media_error_view *error) {
 if(visitor_copy(value)) return result_ok;
 char payload[1024];
 const int n = snprintf(payload, sizeof(payload), "{\"context\":{\"client\":{%s,\"userAgent\":\"%s\"}}}",
                        "\"clientName\":\"VISIONOS\",\"clientVersion\":\"1.02\",\"hl\":\"en\",\"deviceMake\":\"Apple\","
                        "\"deviceModel\":\"RealityDevice17,1\",\"osName\":\"visionOS\",\"osVersion\":\"26.5.23O471\"",
                        player_agent);
 const strview headers[] = {text_from("Content-Type: application/json"), text_from("X-YouTube-Client-Name: 101"), text_from("X-YouTube-Client-Version: 1.02")};
 const sources_http request = {.url = text_from("https://youtubei.googleapis.com/youtubei/v1/visitor_id?prettyPrint=false"),
                               .user_agent = text_from(player_agent),
                               .body = {payload, (size_t)n},
                               .headers = headers,
                               .header_count = _Countof(headers)};
 strview body = {};
 HttpReply *owner = nullptr;
 media_result status = sources_get(host, &request, &body, &owner, error);
 if(status != result_ok) return status;
 yyjson_doc *doc = read_object(body);
 reply_free(owner);
 defer yyjson_doc_free(doc);
 yyjson_val *root = yyjson_doc_get_root(doc);
 const strview v = json_field(yyjson_obj_get(root, "responseContext"), "visitorData");
 if(!doc || yyjson_obj_get(root, "error") || !v.size || v.size >= visitor_cap || !yt_id_chars(v, true)) return error_bad_media(error, "youtube public visitor context unavailable");
 memcpy(value, v.data, v.size);
 value[v.size] = 0;
 visitor_update(v);
 return result_ok;
}
media_result yt_player_request(sources_host *host, strview id, yyjson_doc **out, media_error_view *error) {
 *out = nullptr;
 static constexpr char header_prefix[] = "X-Goog-Visitor-Id: ";
 struct {
  char payload[sizeof("{\"videoId\":\"%.*s\",\"context\":{\"client\":{%s,\"userAgent\":\"%s\",\"visitorData\":\"%s\"}}}") + 11UL +
               sizeof("\"clientName\":\"VISIONOS\",\"clientVersion\":\"1.02\",\"hl\":\"en\",\"deviceMake\":\"Apple\","
                      "\"deviceModel\":\"RealityDevice17,1\",\"osName\":\"visionOS\",\"osVersion\":\"26.5.23O471\"") +
               sizeof(player_agent) + visitor_cap];
  char visitor_header[sizeof(header_prefix) - 1 + visitor_cap];
 } *buffers = malloc(sizeof(*buffers));
 if(!buffers) return error_oom(error);
 defer free(buffers);
 memcpy(buffers->visitor_header, header_prefix, sizeof(header_prefix) - 1);
 char *visitor_id = buffers->visitor_header + sizeof(header_prefix) - 1;
 media_result status = visitor(host, visitor_id, error);
 if(status != result_ok) return status;
 const int n =
 snprintf(buffers->payload, sizeof(buffers->payload), "{\"videoId\":\"%.*s\",\"context\":{\"client\":{%s,\"userAgent\":\"%s\",\"visitorData\":\"%s\"}}}", (int)id.size, id.data,
          "\"clientName\":\"VISIONOS\",\"clientVersion\":\"1.02\",\"hl\":\"en\",\"deviceMake\":\"Apple\","
          "\"deviceModel\":\"RealityDevice17,1\",\"osName\":\"visionOS\",\"osVersion\":\"26.5.23O471\"",
          player_agent, visitor_id);
 const strview headers[] = {text_from("Content-Type: application/json"), text_from("X-YouTube-Client-Name: 101"), text_from("X-YouTube-Client-Version: 1.02"),
                            text_from(buffers->visitor_header)};
 const sources_http request = {.url = text_from("https://youtubei.googleapis.com/youtubei/v1/player?prettyPrint=false"),
                               .user_agent = text_from(player_agent),
                               .body = {buffers->payload, (size_t)n},
                               .headers = headers,
                               .header_count = _Countof(headers)};
 strview body = {};
 HttpReply *owner = nullptr;
 status = sources_get(host, &request, &body, &owner, error);
 if(status != result_ok) return status;
 yyjson_doc *doc = read_object(body);
 reply_free(owner);
 if(!doc) return error_bad_media(error, "invalid youtube response");
 defer if(!*out) yyjson_doc_free(doc);
 yyjson_val *root = yyjson_doc_get_root(doc);
 const strview actual = json_field(yyjson_obj_get(root, "videoDetails"), "videoId");
 if(!text_is(json_field(yyjson_obj_get(root, "playabilityStatus"), "status"), "OK")) return error_set(error, media_rejected, access_err, "youtube player denied");
 if(yyjson_obj_get(root, "error") || !text_equal(actual, id)) return error_bad_media(error, "youtube player identity mismatch");
 *out = doc;
 return result_ok;
}
static bool digit_at(strview value, size_t at) { return at < value.size && ascii_digit((unsigned char)value.data[at]); }
static bool visitor_limited(yyjson_val *root) {
 const strview url = json_field(yyjson_arr_get_first(yyjson_obj_get(yyjson_obj_get(root, "streamingData"), "adaptiveFormats")), "url");
 const char *fexp = url.size ? memmem(url.data, url.size, "fexp=", 5) : nullptr;
 if(!fexp) return false;
 const size_t start = (size_t)(fexp - url.data) + 5U;
 const char *end = memchr(url.data + start, '&', url.size - start);
 const strview value = {url.data + start, end ? (size_t)(end - url.data) - start : url.size - start};
 for(size_t at = 0; at + 8U <= value.size; ++at)
  if(!memcmp(value.data + at, "52227522", 8) && (!at || !digit_at(value, at - 1)) && !digit_at(value, at + 8U)) return true;
 return false;
}
static youtube_client youtube_clients[3] = {youtube_visionos, youtube_cast, youtube_tv};
static size_t youtube_client_count = _Countof(youtube_clients);
static const char *const names[] = {[youtube_visionos] = "visionos", [youtube_tv] = "tv", [youtube_cast] = "cast"};
media_result yt_configure(char *const *clients, size_t count, strview token) {
 if(count > _Countof(youtube_clients)) return result_bad_arg;
 for(size_t i = 0; i < count; ++i) {
  size_t client = 0;
  while(client < _Countof(names) && strcmp(clients[i], names[client])) ++client;
  if(client == _Countof(names)) return result_bad_arg;
  youtube_clients[i] = (youtube_client)client;
 }
 if(count) youtube_client_count = count;
 return yt_set_token(token) ? result_ok : result_bad_arg;
}
media_result sources_media(sources_host *host, strview id, uint32_t attempt, strview requested, media_error_view *error) {
 if(attempt >= 3) return error_set(error, result_bad_arg, bad_media_err, "invalid media attempt");
 if(!yt_video_id_ok(id)) return error_set(error, result_bad_arg, bad_media_err, "invalid youtube request");
 media_result status = error_set(error, media_unsupported, error_no_source, "no youtube client for this attempt");
 for(size_t i = 0; i < youtube_client_count; ++i) {
  if(attempt && youtube_clients[i] != youtube_visionos) continue;
  const int64_t started = webcurl_now_ms();
  if(youtube_clients[i] == youtube_visionos) {
   yyjson_doc *doc = nullptr;
   status = yt_player_request(host, id, &doc, error);
   if(status == result_ok && visitor_limited(yyjson_doc_get_root(doc))) {
    log_line(log_debug, "youtube", "visionos · %.*s · visitor limited · retrying", (int)id.size, id.data);
    yyjson_doc_free(doc);
    visitor_invalidate();
    status = yt_player_request(host, id, &doc, error);
    if(status == result_ok && visitor_limited(yyjson_doc_get_root(doc))) status = error_set(error, media_rejected, access_err, "youtube visitor in limited googlevideo experiment");
   }
   if(status == result_ok) status = yt_select_audio(host, yyjson_doc_get_root(doc), attempt, requested, error);
   yyjson_doc_free(doc);
  } else {
   status = yt_tv_media(host, id, youtube_clients[i], requested, error);
  }
  if(log_enabled(log_debug)) {
   const strview detail = status == result_ok ? (strview){} : error->detail.size ? error->detail : text_from("failed");
   log_line(log_debug, "youtube", "%s · %.*s%s%.*s · %s", names[youtube_clients[i]], (int)id.size, id.data, detail.size ? " · " : "", (int)detail.size,
            detail.size ? detail.data : "", log_ms(webcurl_now_ms() - started).text);
  }
  if(status == result_ok || sources_cancelled(host)) return status;
  size_t next = i + 1;
  while(next < youtube_client_count && attempt && youtube_clients[next] != youtube_visionos) ++next;
  if(next < youtube_client_count)
   log_line(log_warn, "youtube", "%s failed · %.*s · %.*s · trying %s", names[youtube_clients[i]], (int)id.size, id.data, (int)error->detail.size, error->detail.data,
            names[youtube_clients[next]]);
 }
 return status;
}
