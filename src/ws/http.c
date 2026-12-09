// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "http-syntax.h"
#include "http-status.h"
#include "connection-state.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
static webcurl_bytes ws_literal(const char *value) { return (webcurl_bytes){.data = (const uint8_t *)value, .len = strlen(value)}; }
static bool ws_respond(ws_conn *connection, ws_payload *payload) {
 const webcurl_result result =
 http_respond(connection->http, payload->status, ws_literal(http_reason(payload->status)), payload->mime, payload->body, payload->close_connection || connection->body_too_large);
 if(result != wc_ok) {
  free(payload);
  return false;
 }
 free(connection->payload);
 connection->payload = payload;
 connection->phase = ws_http_writing;
 connection->wait = 0;
 connection->paused = false;
 connection->deadline_ms = deadline_after(ws_now_ms(), ws_idle_ms);
 ws_http_write(connection);
 return true;
}
static void send_local(ws_conn *connection, unsigned int status, const char *content_type, const char *body) {
 ws_payload *payload = ws_payload_create(status, content_type, body, strlen(body), true, nullptr);
 if(!payload || !ws_respond(connection, payload)) ws_conn_free(connection);
}
void ws_http_write(ws_conn *connection) {
 struct ws_server *server = connection->server;
 webcurl_result result;
 do { result = http_server_flush(connection->http); } while(result == wc_more);
 if(result == wc_want_read || result == wc_want_write) {
  connection->wait = ws_wait_flag(result);
  return;
 }
 if(result != wc_done) {
  ws_conn_free(connection);
  return;
 }
 connection->wait = 0;
 if(connection->phase == http_upgrading) {
  ws_established(connection);
  return;
 }
 if(connection->response) ws_reply_done_cb(connection->response);
 free(connection->payload);
 connection->payload = nullptr;
 ws_lock(server);
 const bool stopping = server->stopping || server->destroyed;
 ws_unlock(server);
 if(stopping || !http_reusable(connection->http)) {
  ws_conn_free(connection);
  return;
 }
 connection->phase = ws_http_reading;
 connection->body_too_large = false;
 connection->deadline_ms = deadline_after(ws_now_ms(), ws_idle_ms);
 ws_http_read(connection);
}
static bool ws_requested(const webcurl_http_head *head) {
 for(size_t index = 0; index < head->field_count; index++)
  if(ws_name_equal(head->fields[index].name, "Upgrade", sizeof("Upgrade") - 1U) && http_has_token(head->fields[index].value, "websocket")) return true;
 return false;
}
static const char *ws_pick_subproto(const struct ws_server *server, const webcurl_http_head *head) {
 for(size_t field = 0; field < head->field_count; field++) {
  if(!ws_name_equal(head->fields[field].name, "Sec-WebSocket-Protocol", sizeof("Sec-WebSocket-Protocol") - 1U)) continue;
  webcurl_bytes list = head->fields[field].value;
  while(list.len) {
   const webcurl_bytes item = http_next_item(&list);
   for(size_t i = 0; i < server->config.subproto_count; ++i) {
    const char *name = server->config.subprotos[i];
    if(strlen(name) == item.len && !memcmp(name, item.data, item.len)) return name;
   }
  }
 }
 return "";
}
static void ws_ws_upgrade(ws_conn *connection, const webcurl_http_head *head, const ws_req_text *text) {
 struct ws_server *server = connection->server;
 const char *subprotocol = ws_pick_subproto(server, head);
 unsigned int reject_status = 403;
 const char *reject_mime = "text/plain; charset=utf-8";
 const char *reject_body = "websocket upgrade rejected";
 ws_req request;
 ws_req_view(&request, head, text, nullptr, 0);
 if(!server->callbacks.websocket_upgrade(server->user_data, &request, subprotocol, strlen(subprotocol), &reject_status, &reject_mime, &reject_body)) {
  send_local(connection, reject_status, reject_mime, reject_body);
  return;
 }
 connection->upgrade_text = malloc(sizeof(*connection->upgrade_text));
 if(!connection->upgrade_text) {
  ws_conn_free(connection);
  return;
 }
 *connection->upgrade_text = *text;
 if(http_upgrade(connection->http, ws_literal(subprotocol)) != wc_ok) {
  free(connection->upgrade_text);
  connection->upgrade_text = nullptr;
  send_local(connection, 400, "text/plain; charset=utf-8", "invalid WebSocket handshake");
  return;
 }
 connection->phase = http_upgrading;
 connection->wait = 0;
 connection->deadline_ms = deadline_after(ws_now_ms(), ws_idle_ms);
 ws_http_write(connection);
}
static void ws_dispatch(ws_conn *connection) {
 struct ws_server *server = connection->server;
 const webcurl_http_head *head = http_server_head(connection->http);
 ws_req request;
 ws_req_text text;
 connection->phase = ws_http_waiting;
 connection->wait = 0;
 connection->paused = false;
 if(!head) {
  ws_conn_free(connection);
  return;
 }
 if(!req_text_init(head, &text)) {
  send_local(connection, 400, "text/plain; charset=utf-8", "invalid request");
  return;
 }
 ws_lock(server);
 const bool stopping = server->stopping || server->destroyed;
 ws_unlock(server);
 if(stopping) {
  ws_conn_free(connection);
  return;
 }
 if(ws_requested(head)) {
  ws_ws_upgrade(connection, head, &text);
  return;
 }
 struct ws_reply *response = ws_reply_create(server, connection);
 if(!response) {
  ws_conn_free(connection);
  return;
 }
 connection->response = response;
 ws_req_view(&request, head, &text, connection->body, connection->body_length);
 server->callbacks.http_request(server->user_data, &request, response);
 free(connection->body);
 connection->body = nullptr;
 connection->body_length = 0;
 connection->body_capacity = 0;
}
static bool ws_body_append(ws_conn *connection, webcurl_bytes chunk) {
 const size_t limit = connection->server->config.max_body_size;
 size_t required;
 if(connection->body_length > limit || ckd_add(&required, connection->body_length, chunk.len) || required > limit) {
  connection->body_too_large = true;
  return true;
 }
 if(required > connection->body_capacity) {
  uint8_t *body = grow_array(connection->body, &connection->body_capacity, required, 4096, limit, 1);
  if(!body) return false;
  connection->body = body;
 }
 if(chunk.len) memcpy(connection->body + connection->body_length, chunk.data, chunk.len);
 connection->body_length = required;
 return true;
}
static void too_large(ws_conn *connection) {
 connection->body_too_large = true;
 free(connection->body);
 connection->body = nullptr;
 connection->body_length = 0;
 connection->body_capacity = 0;
 connection->phase = ws_http_waiting;
 send_local(connection, 413, "text/plain; charset=utf-8", "request body too large");
}
void ws_http_read(ws_conn *connection) {
 const size_t limit = connection->server->config.max_body_size;
 for(;;) {
  webcurl_bytes chunk;
  const webcurl_result result = http_receive(connection->http, &chunk);
  switch(result) {
  case wc_headers: {
   const webcurl_http_head *head = http_server_head(connection->http);
   connection->deadline_ms = deadline_after(ws_now_ms(), ws_idle_ms);
   if(head && head->has_length && head->content_length > limit) {
    too_large(connection);
    return;
   }
   break;
  }
  case wc_body:
   connection->deadline_ms = deadline_after(ws_now_ms(), ws_idle_ms);
   if(!ws_body_append(connection, chunk)) {
    ws_conn_free(connection);
    return;
   }
   if(connection->body_too_large) {
    too_large(connection);
    return;
   }
   break;
  case wc_done: ws_dispatch(connection); return;
  case wc_more: break;
  case wc_want_read:
  case wc_want_write: connection->wait = ws_wait_flag(result); return;
  default: ws_conn_free(connection); return;
  }
 }
}
void ws_process_reply(struct ws_reply *response, ws_payload *payload) {
 struct ws_server *server = response->server;
 ws_lock(server);
 ws_conn *connection = response->connection;
 const bool reject = response->state != ws_reply_queued || server->stopping || server->destroyed || !connection;
 if(!reject) response->state = ws_reply_writing;
 ws_unlock(server);
 if(reject) {
  free(payload);
  ws_reply_abort(response);
  return;
 }
 if(connection->phase != ws_http_waiting) {
  free(payload);
  ws_conn_free(connection);
  return;
 }
 if(!ws_respond(connection, payload)) {
  ws_conn_free(connection);
  return;
 }
 if(connection->phase != ws_dead) ws_set_interest(connection);
}
