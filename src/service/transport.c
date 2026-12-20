// SPDX-License-Identifier: Apache-2.0
#include "transport.h"
#include "catalog.h"
#include "lyrics.h"
#include "migrate.h"
#include "service-state.h"
#include "../protocol/responses.h"
#include "../log/log.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define ws_unavailable "service is unavailable"
struct ServiceAdapter {
 Service *service;
 ws_server *server;
 bool stopping;
 media_catalog *catalog;
 media_resolver *resolver;
 LyricsRuntime *lyrics;
 migration *migration;
};
static strview request_header(const ws_req *request, const char *name) {
 size_t value_length = 0;
 const char *value = ws_req_header(request, name, strlen(name), &value_length);
 return text_view(value, value_length);
}
static void send_error(ws_reply *response, unsigned int status, const char *body) { (void)reply_send(response, status, "application/json", body, strlen(body)); }
static bool versioned_path(strview path, const char *suffix) { return (text_take(&path, "/v1/") || (lavalink && text_take(&path, "/v4/"))) && text_is(path, suffix); }
static void on_http_request(void *user_data, const ws_req *request, ws_reply *link_reply) {
 ServiceAdapter *adapter = user_data;
 if(!adapter->service || adapter->stopping) {
  send_error(link_reply, 503, "{\"error\":\"Service Unavailable\"}");
  return;
 }
 const strview authorization = request_header(request, "Authorization");
 const routerequest svc_request = {
 .method = text_view(request->method, request->method_length),
 .path = text_view(request->path, request->path_length),
 .query = text_view(request->query, request->query_length),
 .authorization = authorization,
 .body = (const char *)request->body,
 .body_size = request->body_length,
 };
 if(migrate_route(&adapter->migration, adapter->service, &svc_request, link_reply, mono_ms())) return;
 if(adapter->resolver && text_is(svc_request.method, "GET") && versioned_path(svc_request.path, "loadtracks") && authorize(adapter->service, authorization)) {
  load_tracks(adapter->resolver, svc_request.query, svc_request.path.data[2] == '1', link_reply);
  return;
 }
 if(adapter->lyrics && text_is(svc_request.method, "GET") && versioned_path(svc_request.path, "lyrics") && authorize(adapter->service, authorization)) {
  lyrics_load(adapter->lyrics, svc_request.query, link_reply);
  return;
 }
 route_reply svc_reply = {};
 if(!service_http(adapter->service, &svc_request, &svc_reply)) {
  http_reply_free(&svc_reply);
  send_error(link_reply, 500, "{\"error\":\"Internal Server Error\"}");
  return;
 }
 const ws_result send_result =
 reply_send(link_reply, (unsigned int)svc_reply.status, !svc_reply.content_type ? "application/json" : svc_reply.content_type, svc_reply.body.data, svc_reply.body.size);
 http_reply_free(&svc_reply);
 if(send_result != ws_ok) send_error(link_reply, 500, "{\"error\":\"Internal Server Error\"}");
}
static bool reject_ws(unsigned int *status, const char **body, unsigned int code, const char *message) {
 *status = code;
 *body = message;
 return false;
}
static bool on_ws_upgrade(void *user_data, const ws_req *request, unsigned int *reject_status, const char **reject_mime, const char **reject_body) {
 ServiceAdapter *adapter = user_data;
 *reject_status = 400;
 *reject_mime = "application/json";
 *reject_body = "{\"error\":\"invalid websocket request\"}";
 if(!adapter->service || adapter->stopping) return reject_ws(reject_status, reject_body, 503, ws_unavailable);
 if(!text_is(text_view(request->method, request->method_length), "GET")) return reject_ws(reject_status, reject_body, 405, "{\"error\":\"Method Not Allowed\"}");
 if(!versioned_path(text_view(request->path, request->path_length), "websocket")) return reject_ws(reject_status, reject_body, 404, "{\"error\":\"Not Found\"}");
 if(!authorize(adapter->service, request_header(request, "Authorization"))) {
  log_line(log_debug, "server", "unauthorized · websocket");
  return reject_ws(reject_status, reject_body, 401, "{\"error\":\"Unauthorized\"}");
 }
 if(!discord_id_valid(request_header(request, "user-id"))) return reject_ws(reject_status, reject_body, 400, "{\"error\":\"invalid user-id header\"}");
 const strview client_name = request_header(request, "client-name");
 if(!client_name.size) return reject_ws(reject_status, reject_body, 400, "{\"error\":\"invalid client-name header\"}");
 return true;
}
static void on_ws_open(void *user_data, uint64_t connection_id, const ws_req *request) {
 ServiceAdapter *adapter = user_data;
 if(!adapter->service || adapter->stopping) {
  ws_ws_close(adapter->server, connection_id, 1011, ws_unavailable, sizeof(ws_unavailable) - 1U);
  return;
 }
 const uint64_t now_ms = mono_ms();
 const strview user_id = request_header(request, "user-id");
 const strview client_name = request_header(request, "client-name");
 const strview wanted_session_id = request_header(request, "session-id");
 const bool v1 = text_is(text_view(request->path, request->path_length), "/v1/websocket");
 const service_rc status = service_ws_open(adapter->service, connection_id, v1, user_id, client_name, wanted_session_id, now_ms);
 if(status != service_ok) {
  const uint16_t close_code = status == svc_rejected ? 1008 : 1011;
  ws_ws_close(adapter->server, connection_id, close_code, "websocket session initialization failed", sizeof("websocket session initialization failed") - 1U);
 }
}
static void on_ws_close(void *user_data, uint64_t connection_id, uint16_t, const uint8_t *, size_t) {
 ServiceAdapter *adapter = user_data;
 if(!adapter->service) return;
 service_ws_close(adapter->service, connection_id, mono_ms());
}
static void link_shutdown(void *user_data) {
 ServiceAdapter *adapter = user_data;
 adapter->stopping = true;
}
ServiceAdapter *adapter_create(void) { return calloc(1, sizeof(ServiceAdapter)); }
static void adapter_wake(void *context) {
 ServiceAdapter *adapter = context;
 ws_server_post(adapter->server, adapter_tick, adapter, nullptr);
}
void bind_service(ServiceAdapter *adapter, Service *service) {
 if(!adapter) return;
 adapter->service = service;
 if(service) service->wake = adapter_wake;
}
void bind_server(ServiceAdapter *adapter, ws_server *server) { adapter->server = server; }
bool start_catalog(ServiceAdapter *adapter, const config *config) {
 if(catalog_create(config, &adapter->catalog) != result_ok || resolver_create(adapter->catalog, adapter->server, &adapter->resolver) != result_ok) return false;
 if(config->lyrics) {
  adapter->lyrics = lyrics_create();
  if(!adapter->lyrics) return false;
  adapter->service->lyrics = adapter->lyrics;
 }
 adapter->service->resolver = adapter->resolver;
 adapter->service->catalog = adapter->catalog;
 return true;
}
void stop_catalog(ServiceAdapter *adapter) {
 if(!adapter) return;
 migrate_stop(&adapter->migration);
 lyrics_stop(adapter->lyrics);
 if(adapter->resolver) {
  adapter->service->resolver = nullptr;
  resolver_stop(adapter->resolver);
 }
}
bool free_catalog(ServiceAdapter *adapter) {
 if(!adapter) return true;
 if(adapter->service || resolver_release(adapter->resolver) != result_ok) return false;
 free(adapter->catalog);
 lyrics_free(adapter->lyrics);
 return true;
}
ws_callbacks adapter_cbs(void) {
 return (ws_callbacks){
 .http_request = on_http_request,
 .websocket_upgrade = on_ws_upgrade,
 .websocket_open = on_ws_open,
 .websocket_close = on_ws_close,
 .shutdown = link_shutdown,
 };
}
bool adapter_send(void *context, uint64_t connection, const char *data, size_t size) {
 ServiceAdapter *adapter = context;
 return ws_ws_send(adapter->server, connection, data, size, ws_text) == ws_ok;
}
void adapter_tick(void *user_data) {
 ServiceAdapter *adapter = user_data;
 if(!adapter->service || adapter->stopping) return;
 const uint64_t now_ms = mono_ms();
 service_tick(adapter->service, now_ms);
 migrate_tick(&adapter->migration, adapter->service, now_ms);
}
