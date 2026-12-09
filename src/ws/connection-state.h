// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "server-state.h"
#include "request.h"
#include "response.h"
static constexpr int64_t ws_idle_ms = 30000;
static constexpr size_t close_reason_max = 123;
typedef enum ws_phase { ws_http_reading = 0, ws_http_waiting, ws_http_writing, http_upgrading, ws_open, ws_dead } ws_phase;
typedef struct ws_message {
 struct ws_message *next;
 size_t length;
 size_t accounted_bytes;
 ws_ws_opcode opcode;
 uint8_t data[];
} ws_message;
static inline void msg_list_free(ws_message *message) {
 while(message) {
  ws_message *next = message->next;
  free(message);
  message = next;
 }
}
typedef struct ws_conn {
 struct ws_server *server;
 struct ws_conn *next;
 struct ws_conn *previous;
 struct ws_conn *dead_next;
 struct ws_conn *hash_next;
 ws_phase phase;
 http_server_conn *http;
 ws_link *ws;
 int fd;
 uint32_t interest;
 uint32_t wait;
 uint32_t write_wait;
 bool registered;
 bool paused;
 bool ready;
 bool body_too_large;
 uint8_t *body;
 size_t body_length;
 size_t body_capacity;
 int64_t deadline_ms;
 struct ws_reply *response;
 ws_payload *payload;
 ws_req_text *upgrade_text;
 uint64_t id;
 bool established;
 bool close_requested;
 bool close_enqueued;
 bool close_flushed;
 bool peer_closed;
 bool awaiting_pong;
 uint16_t close_code;
 uint8_t close_reason[close_reason_max];
 size_t close_reason_len;
 size_t send_bytes;
 ws_message *send_head;
 ws_message *send_tail;
 int64_t next_ping_ms;
 int64_t pong_by_ms;
 int64_t close_by_ms;
 uint8_t ping_payload[8];
 uint64_t ping_sequence;
} ws_conn;
typedef enum ws_reply_state { ws_reply_open = 0, ws_reply_queued, ws_reply_writing, ws_reply_done, ws_reply_aborted } ws_reply_state;
struct ws_reply {
 struct ws_server *server;
 ws_conn *connection;
 unsigned int references;
 ws_reply_state state;
 abort_fn abort_callback;
 void *abort_user_data;
 ws_destroy_fn abort_destroy;
 struct ws_reply *next;
 struct ws_reply **previous_next;
};
[[nodiscard]] struct ws_reply *ws_reply_create(struct ws_server *server, ws_conn *connection);
void ws_reply_abort(struct ws_reply *response);
void ws_reply_done_cb(struct ws_reply *response);
void ws_conn_free(ws_conn *connection);
void ws_set_interest(ws_conn *connection);
void ws_http_read(ws_conn *connection);
void ws_http_write(ws_conn *connection);
void ws_established(ws_conn *connection);
void ws_process_reply(struct ws_reply *response, ws_payload *payload);
static inline uint32_t ws_wait_flag(webcurl_result result) { return result == wc_want_write ? wc_writable : wc_readable; }
