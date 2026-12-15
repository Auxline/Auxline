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
struct ServiceConn {
 struct ServiceAdapter *adapter;
 uint64_t id;
 char session_id[session_id_len + 1U];
 bool active;
};
typedef struct ServiceConn ServiceConn;
struct ServiceAdapter {
 Service *service;
 ws_server *server;
 uint64_t last_now_ms;
 bool stopping;
 CatalogRuntime *catalog;
 LyricsRuntime *lyrics;
 migration *migration;
 ServiceConn connections[max_players];
};
static strview request_header(const ws_req *request, const char *name) {
 size_t value_length = 0;
 const char *value = ws_req_header(request, name, strlen(name), &value_length);
 return text_view(value, value_length);
}
static void send_error(ws_reply *response, unsigned int status, const char *body) { (void)reply_send(response, status, "application/json", body, strlen(body)); }
static ServiceConn *conn_acquire(ServiceAdapter *adapter, uint64_t connection_id) {
 for(size_t index = 0; index < _Countof(adapter->connections); ++index) {
  ServiceConn *connection = &adapter->connections[index];
  if(!connection->active) {
   *connection = (ServiceConn){
   .adapter = adapter,
   .id = connection_id,
   .active = true,
   };
   return connection;
  }
 }
 return nullptr;
}
static ServiceConn *conn_find(ServiceAdapter *adapter, uint64_t connection_id) {
 for(size_t index = 0; index < _Countof(adapter->connections); ++index) {
  ServiceConn *connection = &adapter->connections[index];
  if(connection->active && connection->id == connection_id) return connection;
 }
 return nullptr;
}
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
 if(migrate_route(&adapter->migration, adapter->service, &svc_request, link_reply, adapter->last_now_ms)) return;
 if(adapter->catalog && text_is(svc_request.method, "GET") && versioned_path(svc_request.path, "loadtracks") && authorize(adapter->service, authorization)) {
  catalog_rt_load(adapter->catalog, svc_request.query, svc_request.path.data[2] == '1', link_reply);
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
static bool on_ws_upgrade(void *user_data, const ws_req *request, const char *subprotocol, size_t subproto_len, unsigned int *reject_status, const char **reject_mime,
                          const char **reject_body) {
 ServiceAdapter *adapter = user_data;
 *reject_status = 400;
 *reject_mime = "application/json";
 *reject_body = "{\"error\":\"invalid websocket request\"}";
 if(!adapter->service || adapter->stopping) return reject_ws(reject_status, reject_body, 503, ws_unavailable);
 if(!text_is(text_view(request->method, request->method_length), "GET")) return reject_ws(reject_status, reject_body, 405, "{\"error\":\"Method Not Allowed\"}");
 if(!versioned_path(text_view(request->path, request->path_length), "websocket")) return reject_ws(reject_status, reject_body, 404, "{\"error\":\"Not Found\"}");
 if(subproto_len && (subproto_len != sizeof("lavalink") - 1U || memcmp(subprotocol, "lavalink", sizeof("lavalink") - 1U))) return false;
 if(!authorize(adapter->service, request_header(request, "Authorization"))) {
  log_line(log_warn, "server", "unauthorized · websocket");
  return reject_ws(reject_status, reject_body, 401, "{\"error\":\"Unauthorized\"}");
 }
 if(!discord_id_valid(request_header(request, "user-id"))) return reject_ws(reject_status, reject_body, 400, "{\"error\":\"invalid user-id header\"}");
 const strview client_name = request_header(request, "client-name");
 if(!client_name.size || client_name.size > 128) return reject_ws(reject_status, reject_body, 400, "{\"error\":\"invalid client-name header\"}");
 return true;
}
static void on_ws_open(void *user_data, uint64_t connection_id, const ws_req *request) {
 ServiceAdapter *adapter = user_data;
 if(!adapter->service || adapter->stopping) {
  ws_ws_close(adapter->server, connection_id, 1011, ws_unavailable, sizeof(ws_unavailable) - 1U);
  return;
 }
 ServiceConn *connection = conn_acquire(adapter, connection_id);
 if(!connection) {
  ws_ws_close(adapter->server, connection_id, 1013, "server connection capacity reached", sizeof("server connection capacity reached") - 1U);
  return;
 }
 uint64_t now_ms = 0;
 if(!mono_ms(&now_ms)) {
  ws_ws_close(adapter->server, connection_id, 1011, ws_unavailable, sizeof(ws_unavailable) - 1U);
  *connection = (ServiceConn){};
  return;
 }
 adapter->last_now_ms = now_ms;
 const strview user_id = request_header(request, "user-id");
 const strview client_name = request_header(request, "client-name");
 const strview wanted_session_id = request_header(request, "session-id");
 const bool v1 = text_is(text_view(request->path, request->path_length), "/v1/websocket");
 const service_rc status = service_ws_open(adapter->service, connection, v1, user_id, client_name, wanted_session_id, now_ms, connection->session_id);
 if(status != service_ok) {
  const uint16_t close_code = status == svc_invalid || status == svc_rejected ? 1008 : 1011;
  ws_ws_close(adapter->server, connection_id, close_code, "websocket session initialization failed", sizeof("websocket session initialization failed") - 1U);
  *connection = (ServiceConn){};
 }
}
static void on_ws_message(void *user_data, uint64_t connection_id, const uint8_t *, size_t, ws_ws_opcode) {
 ServiceAdapter *adapter = user_data;
 ws_ws_close(adapter->server, connection_id, 1003, "client messages are not supported", sizeof("client messages are not supported") - 1U);
}
static void on_ws_close(void *user_data, uint64_t connection_id, uint16_t, const uint8_t *, size_t) {
 ServiceAdapter *adapter = user_data;
 ServiceConn *connection = conn_find(adapter, connection_id);
 if(!connection) return;
 uint64_t now_ms;
 if(!mono_ms(&now_ms)) now_ms = adapter->last_now_ms;
 const strview session_id = text_view(connection->session_id, strnlen(connection->session_id, sizeof(connection->session_id)));
 if(adapter->service && session_id.size && !service_ws_close(adapter->service, connection, session_id, now_ms)) adapter->stopping = true;
 *connection = (ServiceConn){};
}
static void link_shutdown(void *user_data) {
 ServiceAdapter *adapter = user_data;
 adapter->stopping = true;
}
ServiceAdapter *adapter_create(void) { return calloc(1, sizeof(ServiceAdapter)); }
static void adapter_wake(void *context) {
 ServiceAdapter *adapter = context;
 if(!adapter->server || adapter->stopping) return;
 ws_server_post(adapter->server, adapter_tick, adapter, nullptr);
}
void bind_service(ServiceAdapter *adapter, Service *service) {
 if(!adapter) return;
 adapter->service = service;
 set_wake(service, adapter_wake, adapter);
}
void bind_server(ServiceAdapter *adapter, ws_server *server) { adapter->server = server; }
bool start_catalog(ServiceAdapter *adapter, const config *config) {
 adapter->catalog = catalog_rt_create(config, adapter->server);
 if(!adapter->catalog) return false;
 if(config->lyrics) {
  adapter->lyrics = lyrics_create();
  if(!adapter->lyrics) return false;
  adapter->service->lyrics = adapter->lyrics;
 }
 adapter->service->resolver = catalog_resolver(adapter->catalog);
 adapter->service->catalog = catalog_catalog(adapter->catalog);
 return true;
}
bool stop_catalog(ServiceAdapter *adapter) {
 if(!adapter) return true;
 migrate_stop(&adapter->migration);
 if(!adapter->catalog) return true;
 lyrics_stop(adapter->lyrics);
 adapter->service->resolver = nullptr;
 return catalog_rt_stop(adapter->catalog);
}
bool free_catalog(ServiceAdapter *adapter) {
 if(!adapter || !adapter->catalog) return true;
 if(adapter->service) return false;
 if(!catalog_rt_free(adapter->catalog)) return false;
 lyrics_free(adapter->lyrics);
 adapter->lyrics = nullptr;
 adapter->catalog = nullptr;
 return true;
}
ws_callbacks adapter_cbs(void) {
 return (ws_callbacks){
 .http_request = on_http_request,
 .websocket_upgrade = on_ws_upgrade,
 .websocket_open = on_ws_open,
 .websocket_message = on_ws_message,
 .websocket_close = on_ws_close,
 .shutdown = link_shutdown,
 };
}
bool adapter_send(void *context, void *conn_ptr, const char *data, size_t size) {
 ServiceAdapter *adapter = context;
 ServiceConn *connection = conn_ptr;
 if(!connection || !data || !adapter->server || !connection->active || connection->adapter != adapter) return false;
 return ws_ws_send(adapter->server, connection->id, data, size, ws_text) == ws_ok;
}
void adapter_tick(void *user_data) {
 ServiceAdapter *adapter = user_data;
 uint64_t now_ms = 0;
 if(!adapter->service || adapter->stopping || !mono_ms(&now_ms)) return;
 adapter->last_now_ms = now_ms;
 service_tick(adapter->service, now_ms);
 migrate_tick(&adapter->migration, adapter->service, now_ms);
}
