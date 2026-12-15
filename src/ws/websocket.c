// SPDX-License-Identifier: Apache-2.0
#include "byte-order.h"
#include "websocket.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
static webcurl_bytes ws_bytes(const void *data, size_t length) { return (webcurl_bytes){.data = data, .len = length}; }
static size_t ws_bucket(uint64_t id) { return (size_t)(id % 257UL); }
ws_conn *ws_find_locked(struct ws_server *server, uint64_t id) {
 if(!id) return nullptr;
 for(ws_conn *connection = server->websocket_buckets[ws_bucket(id)]; connection != nullptr; connection = connection->hash_next)
  if(connection->id == id) return connection;
 return nullptr;
}
void ws_ws_remove(struct ws_server *server, ws_conn *connection) {
 ws_lock(server);
 ws_conn **cursor = &server->websocket_buckets[ws_bucket(connection->id)];
 while(*cursor && *cursor != connection) cursor = &(*cursor)->hash_next;
 if(*cursor) {
  *cursor = connection->hash_next;
  connection->hash_next = nullptr;
 }
 connection->established = false;
 ws_unlock(server);
}
static void ws_set_close(ws_conn *connection, uint16_t close_code, const uint8_t *reason, size_t reason_length) {
 if(reason_length > close_reason_max) reason_length = close_reason_max;
 connection->close_code = close_code;
 connection->close_reason_len = reason_length;
 if(reason_length) memcpy(connection->close_reason, reason, reason_length);
}
static void ws_mark_ready(ws_conn *connection) {
 if(!connection->ready) {
  connection->ready = true;
  connection->server->ready_count++;
 }
}
static void ws_ws_fail(ws_conn *connection, uint16_t close_code, const char *reason) {
 if(!connection->close_enqueued && !connection->peer_closed) ws_set_close(connection, close_code, (const uint8_t *)reason, strlen(reason));
 ws_conn_free(connection);
}
void ws_established(ws_conn *connection) {
 struct ws_server *server = connection->server;
 const ws_server_config *config = &server->config;
 ws_link *ws = http_take_ws(connection->http, config->ws_msg_max, config->ws_msg_max < 65472 ? 65536 : config->ws_msg_max + 64U, 16384);
 const webcurl_http_head *head = http_server_head(connection->http);
 ws_req request;
 if(!ws) {
  ws_conn_free(connection);
  return;
 }
 connection->ws = ws;
 ws_lock(server);
 const bool stopping = server->stopping || server->destroyed || server->next_conn_id == UINT64_MAX;
 if(!stopping) {
  const size_t bucket = ws_bucket(server->next_conn_id);
  connection->id = server->next_conn_id++;
  connection->hash_next = server->websocket_buckets[bucket];
  server->websocket_buckets[bucket] = connection;
  connection->established = true;
 }
 ws_unlock(server);
 if(stopping) {
  ws_conn_free(connection);
  return;
 }
 connection->phase = ws_open;
 connection->wait = 0;
 connection->write_wait = 0;
 connection->next_ping_ms = deadline_after(ws_now_ms(), (int64_t)config->ws_ping_ms);
 if(connection->upgrade_text) {
  ws_req_view(&request, head, connection->upgrade_text, nullptr, 0);
  server->callbacks.websocket_open(server->user_data, connection->id, &request);
 }
 free(connection->upgrade_text);
 connection->upgrade_text = nullptr;
 http_server_free(connection->http);
 connection->http = nullptr;
 if(connection->phase == ws_open) ws_mark_ready(connection);
}
void ws_ws_read(ws_conn *connection) {
 struct ws_server *server = connection->server;
 connection->wait = 0;
 for(unsigned int iteration = 0; iteration < 64; iteration++) {
  webcurl_ws_event event;
  const webcurl_result result = ws_conn_recv(connection->ws, &event);
  switch(result) {
  case wc_message:
   if(!connection->close_enqueued) server->callbacks.websocket_message(server->user_data, connection->id, event.data.data, event.data.len, event.opcode == 2 ? ws_binary : ws_text);
   if(connection->phase != ws_open) return;
   break;
  case wc_pong:
   if(connection->awaiting_pong && event.data.len == sizeof(connection->ping_payload) && !memcmp(event.data.data, connection->ping_payload, sizeof(connection->ping_payload))) {
    connection->awaiting_pong = false;
    connection->next_ping_ms = deadline_after(ws_now_ms(), (int64_t)server->config.ws_ping_ms);
   }
   if(connection->phase != ws_open) return;
   break;
  case wc_ping: break;
  case wc_close:
   connection->peer_closed = true;
   connection->close_by_ms = deadline_after(ws_now_ms(), 15000);
   ws_lock(server);
   connection->close_requested = true;
   ws_unlock(server);
   if(!connection->close_enqueued) {
    if(event.data.len >= 2) ws_set_close(connection, read_be16(event.data.data), event.data.data + 2U, event.data.len - 2U);
    else ws_set_close(connection, 1005, nullptr, 0);
   }
   ws_ws_pump(connection);
   return;
  case wc_done:
   if(connection->peer_closed && (!connection->close_flushed || ws_conn_queued(connection->ws))) ws_ws_pump(connection);
   else ws_conn_free(connection);
   return;
  case wc_more: break;
  case wc_want_read: return;
  case wc_want_write: connection->wait = wc_writable; return;
  case wc_limit: ws_ws_fail(connection, 1009, "message too large"); return;
  case wc_invalid: ws_ws_fail(connection, 1002, "protocol error"); return;
  default: ws_ws_fail(connection, 1006, ""); return;
  }
 }
 ws_mark_ready(connection);
}
static void ws_release_send_bytes(ws_conn *connection, size_t bytes) {
 ws_lock(connection->server);
 connection->send_bytes = connection->send_bytes >= bytes ? connection->send_bytes - bytes : 0;
 ws_unlock(connection->server);
}
static void ws_drop_sendq(ws_conn *connection) {
 ws_message *message = connection->send_head;
 size_t discarded_bytes = 0;
 for(ws_message *item = message; item != nullptr; item = item->next) {
  size_t total;
  discarded_bytes = ckd_add(&total, discarded_bytes, item->accounted_bytes) ? SIZE_MAX : total;
 }
 connection->send_head = nullptr;
 connection->send_tail = nullptr;
 msg_list_free(message);
 if(discarded_bytes) ws_release_send_bytes(connection, discarded_bytes);
}
void ws_ws_pump(ws_conn *connection) {
 struct ws_server *server = connection->server;
 if(connection->peer_closed) ws_drop_sendq(connection);
 for(unsigned int round = 0; round < 4; round++) {
  webcurl_result result;
  while(connection->send_head && !connection->close_enqueued) {
   ws_message *message = connection->send_head;
   const size_t accounted = message->accounted_bytes;
   result = ws_conn_send(connection->ws, (uint8_t)message->opcode, ws_bytes(message->data, message->length));
   if(result == wc_want_write) break;
   if(result != wc_ok) {
    ws_ws_fail(connection, 1011, "send failed");
    return;
   }
   connection->send_head = message->next;
   if(!connection->send_head) connection->send_tail = nullptr;
   free(message);
   ws_release_send_bytes(connection, accounted);
  }
  ws_lock(server);
  const bool close_requested = connection->close_requested;
  ws_unlock(server);
  if(close_requested && !connection->send_head && !connection->close_enqueued && !connection->peer_closed) {
   uint8_t frame[2U + close_reason_max];
   write_be16(frame, connection->close_code);
   if(connection->close_reason_len) memcpy(frame + 2U, connection->close_reason, connection->close_reason_len);
   result = ws_conn_send(connection->ws, 8, ws_bytes(frame, 2U + connection->close_reason_len));
   if(result == wc_ok) {
    connection->close_enqueued = true;
    connection->close_by_ms = deadline_after(ws_now_ms(), 15000);
   } else if(result != wc_want_write) {
    ws_conn_free(connection);
    return;
   }
  }
  do { result = ws_conn_flush(connection->ws); } while(result == wc_more);
  const size_t queued_bytes = ws_conn_queued(connection->ws);
  if((connection->close_enqueued || connection->peer_closed) && !queued_bytes && result != wc_want_write) connection->close_flushed = true;
  if(result == wc_done) {
   if(connection->peer_closed && !queued_bytes) connection->write_wait = 0;
   else ws_conn_free(connection);
   return;
  }
  if(result == wc_want_read || result == wc_want_write) {
   connection->write_wait = ws_wait_flag(result);
   return;
  }
  if(result != wc_ok) {
   ws_ws_fail(connection, 1006, "");
   return;
  }
  connection->write_wait = 0;
  if(connection->wait == wc_writable) connection->wait = 0;
  if((connection->peer_closed && !queued_bytes) || !connection->send_head || connection->close_enqueued) return;
 }
 ws_mark_ready(connection);
}
ws_conn *ws_ws_take(struct ws_server *server, uint64_t id) {
 ws_lock(server);
 ws_conn *connection = ws_find_locked(server, id);
 if(connection && (!connection->established || connection->phase != ws_open)) connection = nullptr;
 ws_unlock(server);
 return connection;
}
void ws_process_send(struct ws_server *server, uint64_t id, ws_message *message) {
 const size_t accounted = message->accounted_bytes;
 ws_conn *connection = ws_ws_take(server, id);
 if(!connection || connection->close_enqueued || connection->peer_closed) {
  if(connection) ws_release_send_bytes(connection, accounted);
  free(message);
  return;
 }
 message->next = nullptr;
 if(!connection->send_tail) connection->send_head = message;
 else connection->send_tail->next = message;
 connection->send_tail = message;
 ws_ws_pump(connection);
 if(connection->phase != ws_dead) ws_set_interest(connection);
}
void ws_req_close(ws_conn *connection, uint16_t close_code, const uint8_t *reason, size_t reason_length) {
 struct ws_server *server = connection->server;
 ws_lock(server);
 const bool requested = !connection->close_requested;
 connection->close_requested = true;
 ws_unlock(server);
 if(!requested) return;
 connection->close_by_ms = deadline_after(ws_now_ms(), 15000);
 ws_set_close(connection, close_code, reason, reason_length);
 ws_ws_pump(connection);
 if(connection->phase != ws_dead) ws_set_interest(connection);
}
static void ws_ws_ping(ws_conn *connection, int64_t now) {
 const uint64_t token = ++connection->ping_sequence ^ connection->id ^ (uint64_t)now;
 memcpy(connection->ping_payload, &token, sizeof(token));
 const webcurl_result result = ws_conn_send(connection->ws, 9, ws_bytes(connection->ping_payload, sizeof(connection->ping_payload)));
 if(result == wc_want_write) return;
 if(result != wc_ok) {
  ws_ws_fail(connection, 1006, "");
  return;
 }
 connection->awaiting_pong = true;
 connection->pong_by_ms = deadline_after(now, (int64_t)connection->server->config.pong_timeout_ms);
 ws_ws_pump(connection);
}
void ws_ws_tick(ws_conn *connection, int64_t now) {
 struct ws_server *server = connection->server;
 if(connection->close_by_ms) {
  if(now >= connection->close_by_ms) ws_conn_free(connection);
 } else if(connection->awaiting_pong) {
  if(now >= connection->pong_by_ms) ws_ws_fail(connection, 1001, "pong timeout");
 } else if(now >= connection->next_ping_ms) {
  ws_lock(server);
  const bool close_requested = connection->close_requested;
  ws_unlock(server);
  if(!close_requested) ws_ws_ping(connection, now);
 }
}
