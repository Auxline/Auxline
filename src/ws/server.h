// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct ws_server ws_server;
typedef struct ws_reply ws_reply;
typedef enum ws_result : uint8_t { ws_ok = 0, ws_bad_arg, ws_too_large, ws_oom, ws_queue_full, ws_closed, ws_responded, ws_io_error } ws_result;
typedef enum ws_ws_opcode : uint8_t { ws_text = 1, ws_binary = 2 } ws_ws_opcode;
typedef struct ws_req {
 const char *method;
 size_t method_length;
 const char *path;
 size_t path_length;
 const char *query;
 size_t query_length;
 const uint8_t *body;
 size_t body_length;
 const struct webcurl_http_head *head;
} ws_req;
typedef struct ws_server_config {
 const char *bind_address;
 uint16_t port;
 const char *const *subprotos;
 size_t subproto_count;
 size_t max_body_size;
 size_t max_reply_size;
 size_t ws_msg_max;
 size_t ws_backlog_max;
 size_t cmd_queue_bytes;
 size_t cmd_queue_items;
 uint32_t ws_ping_ms;
 uint32_t pong_timeout_ms;
 uint32_t service_timeout_ms;
} ws_server_config;
typedef void (*ws_task_fn)(void *user_data);
typedef void (*ws_destroy_fn)(void *user_data);
typedef void (*ws_timer_fn)(void *user_data);
typedef void (*abort_fn)(void *user_data);
typedef struct ws_callbacks {
 void (*http_request)(void *user_data, const ws_req *request, ws_reply *response);
 bool (*websocket_upgrade)(void *user_data, const ws_req *request, const char *subprotocol, size_t subproto_len, unsigned int *reject_status, const char **reject_mime,
                           const char **reject_body);
 void (*websocket_open)(void *user_data, uint64_t connection_id, const ws_req *request);
 void (*websocket_message)(void *user_data, uint64_t connection_id, const uint8_t *payload, size_t payload_length, ws_ws_opcode opcode);
 void (*websocket_close)(void *user_data, uint64_t connection_id, uint16_t close_code, const uint8_t *reason, size_t reason_length);
 void (*shutdown)(void *user_data);
} ws_callbacks;
[[nodiscard]] const char *ws_req_header(const ws_req *request, const char *name, size_t name_length, size_t *value_length);
bool reply_retain(ws_reply *response);
void reply_release(ws_reply *response);
ws_result reply_set_abort(ws_reply *response, abort_fn callback, void *user_data, ws_destroy_fn destroy);
ws_result reply_send(ws_reply *response, unsigned int status, const char *content_type, const void *body, size_t body_length);
ws_result ws_server_post(ws_server *server, ws_task_fn callback, void *user_data, ws_destroy_fn destroy);
uint64_t timer_schedule(ws_server *server, uint32_t delay_ms, uint32_t repeat_ms, ws_timer_fn callback, void *user_data);
bool timer_cancel(ws_server *server, uint64_t timer_id);
ws_result ws_ws_send(ws_server *server, uint64_t connection_id, const void *payload, size_t payload_length, ws_ws_opcode opcode);
ws_result ws_ws_close(ws_server *server, uint64_t connection_id, uint16_t close_code, const void *reason, size_t reason_length);
ws_result ws_server_create(const ws_server_config *config, const ws_callbacks *callbacks, void *user_data, ws_server **out_server, char *error, size_t error_capacity);
ws_result ws_server_run(ws_server *server);
void ws_server_stop(ws_server *server);
void ws_server_destroy(ws_server *server);
