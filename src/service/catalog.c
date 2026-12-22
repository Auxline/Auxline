// SPDX-License-Identifier: Apache-2.0
#include "catalog.h"
#include "../media/internal/source-url.h"
#include "metrics.h"
#include "../protocol/responses.h"
#include "clock.h"
#include "log/log.h"
#include "route.h"
#include "webcurl.h"
#include <stdlib.h>
#include <string.h>
typedef struct loadrequest {
 bool completed;
 bool v1;
 cancel_token *cancel;
 ws_reply *response;
 int64_t started_ms;
 char identifier[];
} loadrequest;
static bool send_json(ws_reply *response, unsigned int status, const jsonreply *body) {
 const ws_result result = reply_send(response, status, "application/json", body->data, body->size);
 return result == ws_ok || result == ws_closed || result == ws_responded;
}
static void send_status(ws_reply *response, bool v1, unsigned int status, const char *reason, const char *message) {
 const char *path = v1 ? "/v1/loadtracks" : "/v4/loadtracks";
 if(status >= 400 && status < 500 && status != 404) log_line(log_debug, "http", "rejected · %u · %s · %s", status, path, message);
 jsonreply body = {};
 if(!write_error((int)status, text_from(reason), text_from(message), text_from(path), wall_ms(), &body)) {
  log_line(log_error, "http", "load error · encode failed · %u", status);
 } else if(!send_json(response, status, &body)) {
  log_line(log_error, "http", "load error · send failed · %u", status);
 }
 json_reply_free(&body);
}
static void request_abort(void *data) { cancel_request(data); }
static void abort_release(void *data) { cancel_release(data); }
static void request_destroy(void *data) {
 loadrequest *request = data;
 if(!request->completed && !cancel_wanted(request->cancel)) send_status(request->response, request->v1, 503, "Service Unavailable", "audio source resolution unavailable");
 cancel_release(request->cancel);
 reply_release(request->response);
 free(request);
}
static char *log_id(char *id) {
 if(strncmp(id, "https://", 8) && strncmp(id, "http://", 7)) return id;
 char *param = strpbrk(id, "?#");
 while(param && (*param == '?' || *param == '&')) {
  char *end = param + 1 + strcspn(param + 1, "&#");
  if(strncmp(param + 1, "si=", 3) && strncmp(param + 1, "drli=", 5) && !(end - param == 8 && !strncmp(param + 1, "list=LM", 7))) param = end;
  else if(*end == '&') memmove(param + 1, end + 1, strlen(end + 1) + 1);
  else memmove(param, end, strlen(end) + 1);
 }
 return id;
}
static void complete(void *data, media_result status, const media_load_result *result, const media_error_view *error) {
 loadrequest *request = data;
 const int64_t now = webcurl_now_ms();
 metric_time(metric_resolve, (uint64_t)(now - request->started_ms));
 request->completed = true;
 if(cancel_wanted(request->cancel)) return;
 jsonreply body = {};
 load_result_view view = {};
 media_error_view failure = {.code = error_internal};
 bool ok;
 if(status == result_ok) {
  results_view(result, &view);
  const int64_t ms = now - request->started_ms;
  ok = response_load(&view, &body);
  if(ok && log_enabled(log_debug)) {
   log_line(log_debug, "load", "%s · %zu track%s · %s", log_id(request->identifier), view.track_count, view.track_count == 1 ? "" : "s", log_ms(ms).text);
  }
 } else {
  if(error && error->detail.data) failure = *error;
  else if(status == media_unsupported) failure.code = error_no_source;
  if(status != media_unsupported) {
   const strview reason = failure.detail.size ? failure.detail : text_from("source resolver unavailable");
   log_line(log_warn, "load", "failed · %s · %.*s", log_id(request->identifier), (int)reason.size, reason.data);
  }
  ok = reply_load_failure(failure.code, &body);
 }
 if(!ok) send_status(request->response, request->v1, 500, "Internal Server Error", "could not serialize source result");
 else if(!send_json(request->response, 200, &body)) send_status(request->response, request->v1, 503, "Service Unavailable", "audio source response unavailable");
 json_reply_free(&body);
}
void load_tracks(media_resolver *resolver, strview query, bool v1, ws_reply *response) {
 char identifier[ref_max_bytes];
 size_t size;
 if(!route_track(query, "identifier", identifier, sizeof(identifier), &size)) {
  send_status(response, v1, 400, "Bad Request", "missing or invalid identifier");
  return;
 }
 loadrequest *request = calloc(1, sizeof(*request) + size + 1U);
 if(!request) goto unavailable;
 if(cancel_create(&request->cancel) != result_ok) {
  free(request);
  goto unavailable;
 }
 if(!reply_retain(response)) {
  cancel_release(request->cancel);
  free(request);
  return;
 }
 request->response = response;
 request->v1 = v1;
 request->started_ms = webcurl_now_ms();
 memcpy(request->identifier, identifier, size);
 cancel_retain(request->cancel);
 if(reply_set_abort(response, request_abort, request->cancel, abort_release) != ws_ok) {
  cancel_release(request->cancel);
  request_destroy(request);
  return;
 }
 const media_result status = resolver_resolve(resolver, (strview){request->identifier, size}, request->cancel, complete, request, request_destroy);
 if(status == result_ok) return;
 if(status == result_bad_arg) {
  request->completed = true;
  send_status(response, v1, 400, "Bad Request", "invalid identifier");
 } else {
  complete(request, status, nullptr, nullptr);
 }
 request_destroy(request);
 return;
unavailable:
 send_status(response, v1, 503, "Service Unavailable", "audio source resolution unavailable");
}
