// SPDX-License-Identifier: Apache-2.0
#include "catalog.h"
#include "metrics.h"
#include "../protocol/responses.h"
#include "clock.h"
#include "log/log.h"
#include "route.h"
#include "service.h"
#include "sources.h"
#include "webcurl.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
struct CatalogRuntime {
 media_catalog *catalog;
 media_resolver *resolver;
 bool stopped;
};
typedef struct loadrequest {
 atomic_uint references;
 atomic_bool aborted;
 atomic_bool completed;
 bool v1;
 cancel_token *cancel;
 ws_reply *response;
 int64_t started_ms;
 char identifier[];
} loadrequest;
CatalogRuntime *catalog_rt_create(const config *config, ws_server *server) {
 CatalogRuntime *runtime = calloc(1, sizeof(*runtime));
 if(!runtime) return nullptr;
 if(catalog_create(config, &runtime->catalog) == result_ok && resolver_create(runtime->catalog, server, &runtime->resolver) == result_ok) return runtime;
 free(runtime->catalog);
 free(runtime);
 return nullptr;
}
media_catalog *catalog_catalog(CatalogRuntime *runtime) { return runtime->catalog; }
media_resolver *catalog_resolver(CatalogRuntime *runtime) { return runtime->resolver; }
bool catalog_rt_stop(CatalogRuntime *runtime) {
 if(runtime->stopped) return true;
 if(resolver_stop(runtime->resolver) != result_ok) return false;
 runtime->stopped = true;
 return true;
}
bool catalog_rt_free(CatalogRuntime *runtime) {
 if(!runtime) return true;
 if(!catalog_rt_stop(runtime) || resolver_release(runtime->resolver) != result_ok) return false;
 free(runtime->catalog);
 free(runtime);
 return true;
}
static bool send_json(ws_reply *response, unsigned int status, const jsonreply *body) {
 const ws_result result = reply_send(response, status, "application/json", body->data, body->size);
 return result == ws_ok || result == ws_closed || result == ws_responded;
}
static void send_status(ws_reply *response, bool v1, unsigned int status, const char *reason, const char *message) {
 const char *path = v1 ? "/v1/loadtracks" : "/v4/loadtracks";
 if(status >= 400 && status < 500) log_line(status == 404 ? log_debug : log_warn, "http", "rejected · %u · %s · %s", status, path, message);
 jsonreply body = {};
 if(!write_error((int)status, text_from(reason), text_from(message), text_from(path), wall_ms(), &body)) {
  log_line(log_error, "http", "load error · encode failed · %u", status);
 } else if(!send_json(response, status, &body)) {
  log_line(log_error, "http", "load error · send failed · %u", status);
 }
 json_reply_free(&body);
}
static void release_count(loadrequest *request, unsigned int count) {
 if(atomic_fetch_sub_explicit(&request->references, count, memory_order_acq_rel) != count) return;
 cancel_release(request->cancel);
 reply_release(request->response);
 free(request);
}
static void request_release(void *data) { release_count(data, 1); }
static void request_abort(void *data) {
 loadrequest *request = data;
 atomic_store_explicit(&request->aborted, true, memory_order_release);
 cancel_request(request->cancel);
}
static void request_destroy(void *data) {
 loadrequest *request = data;
 if(!atomic_load_explicit(&request->aborted, memory_order_acquire) && !atomic_load_explicit(&request->completed, memory_order_acquire))
  send_status(request->response, request->v1, 503, "Service Unavailable", "audio source resolution unavailable");
 request_release(request);
}
static char *log_id(char *id) {
 if(strncmp(id, "https://", 8) && strncmp(id, "http://", 7)) return id;
 char *param = strpbrk(id, "?#");
 while(param && (*param == '?' || *param == '&')) {
  char *end = param + 1 + strcspn(param + 1, "&#");
  if(strncmp(param + 1, "si=", 3)) param = end;
  else if(*end == '&') memmove(param + 1, end + 1, strlen(end + 1) + 1);
  else memmove(param, end, strlen(end) + 1);
 }
 return id;
}
static void complete(void *data, media_result status, media_load_result *result, const media_error_view *error) {
 loadrequest *request = data;
 const int64_t now = webcurl_now_ms();
 if(request->started_ms >= 0 && now >= request->started_ms) metric_time(metric_resolve, (uint64_t)(now - request->started_ms));
 atomic_store_explicit(&request->completed, true, memory_order_release);
 if(!atomic_load_explicit(&request->aborted, memory_order_acquire)) {
  jsonreply body = {};
  load_result_view view = {};
  media_error_view failure = {.code = error_internal};
  bool ok;
  if(status == result_ok) {
   results_view(result, &view);
   const int64_t ms = now - request->started_ms;
   const bool slow = request->started_ms >= 0 && ms >= 1500;
   ok = response_load(&view, &body);
   if(ok && (slow || log_enabled(log_debug))) {
    log_line(slow ? log_warn : log_debug, "load", "%s%s · %zu track%s · %s", slow ? "slow · " : "", log_id(request->identifier), view.track_count, view.track_count == 1 ? "" : "s",
             log_ms(ms).text);
   }
  } else {
   if(error && error->detail.data) failure = *error;
   else if(status == media_unsupported) { failure.code = error_no_source; }
   const strview reason = failure.detail.size ? failure.detail : (strview){"unsupported source", 18};
   log_line(log_warn, "load", "failed · %s · %.*s", log_id(request->identifier), (int)reason.size, reason.data);
   ok = reply_load_failure(failure.code, &body);
  }
  if(!ok) send_status(request->response, request->v1, 500, "Internal Server Error", "could not serialize source result");
  else if(!send_json(request->response, 200, &body)) send_status(request->response, request->v1, 503, "Service Unavailable", "audio source response unavailable");
  json_reply_free(&body);
 }
 results_free(result);
}
void catalog_rt_load(CatalogRuntime *runtime, strview query, bool v1, ws_reply *response) {
 if(runtime->stopped) goto unavailable;
 char identifier[2048];
 size_t size;
 if(!route_load_id(query, identifier, sizeof(identifier) - 1U, &size)) {
  send_status(response, v1, 400, "Bad Request", "Missing, ambiguous or invalid identifier");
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
 atomic_init(&request->references, 3);
 atomic_init(&request->aborted, false);
 atomic_init(&request->completed, false);
 if(reply_set_abort(response, request_abort, request, request_release) != ws_ok) {
  release_count(request, 3);
  goto unavailable;
 }
 const media_result status = resolver_resolve(runtime->resolver, (strview){request->identifier, size}, request->cancel, complete, request, request_destroy);
 if(status == result_ok) {
  request_release(request);
  return;
 }
 if(status == result_bad_arg) {
  atomic_store_explicit(&request->completed, true, memory_order_release);
  send_status(response, v1, 400, "Bad Request", "invalid identifier");
 } else {
  complete(request, status, nullptr, nullptr);
 }
 release_count(request, 2);
 return;
unavailable:
 send_status(response, v1, 503, "Service Unavailable", "audio source resolution unavailable");
}
