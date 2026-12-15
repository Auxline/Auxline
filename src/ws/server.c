// SPDX-License-Identifier: Apache-2.0
#include "http-syntax.h"
#include "utf8.h"
#include "connection-state.h"
#include "listener.h"
#include "websocket.h"
#include "webcurl.h"
#include <threads.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef enum cmd_kind { cmd_task = 0, cmd_http_reply, cmd_ws_send, cmd_ws_close } cmd_kind;
typedef struct ws_command {
 struct ws_command *next;
 cmd_kind kind;
 size_t accounted_bytes;
 union {
  struct {
   ws_task_fn callback;
   void *user_data;
   ws_destroy_fn destroy;
  } task;
  struct {
   struct ws_reply *response;
   ws_payload *payload;
  } http_reply;
  struct {
   uint64_t connection_id;
   ws_message *message;
  } ws_send;
  struct {
   uint64_t connection_id;
   uint16_t close_code;
   size_t reason_length;
  } ws_close;
 } data;
 uint8_t reason[];
} ws_command;
void ws_server_release(struct ws_server *server) {
 ws_lock(server);
 const bool release = server->references != 0 && --server->references == 0 && server->destroyed;
 ws_unlock(server);
 if(release) ws_server_free(server);
}
static void signal_locked(struct ws_server *server) {
 if(!server->destroyed && server->loop && webcurl_loop_wake(server->loop) != wc_ok) {
  server->loop_failed = true;
  server->stopping = true;
 }
}
void ws_server_signal(struct ws_server *server) {
 ws_lock(server);
 signal_locked(server);
 ws_unlock(server);
}
static ws_result queue_locked(ws_server *server, ws_command *command, size_t allocated) {
 command->accounted_bytes = allocated;
 if(server->destroyed || server->stopping || !server->loop) return ws_closed;
 if(server->command_count >= server->config.cmd_queue_items || server->command_bytes > server->config.cmd_queue_bytes ||
    command->accounted_bytes > server->config.cmd_queue_bytes - server->command_bytes)
  return ws_queue_full;
 command->next = nullptr;
 if(!server->command_tail) server->command_head = command;
 else server->command_tail->next = command;
 server->command_tail = command;
 server->command_count++;
 server->command_bytes += command->accounted_bytes;
 signal_locked(server);
 return ws_ok;
}
static void cmd_free(ws_command *command) {
 switch(command->kind) {
 case cmd_task:
  if(command->data.task.destroy) command->data.task.destroy(command->data.task.user_data);
  break;
 case cmd_http_reply:
  free(command->data.http_reply.payload);
  ws_reply_abort(command->data.http_reply.response);
  reply_release(command->data.http_reply.response);
  break;
 case cmd_ws_send: free(command->data.ws_send.message); break;
 case cmd_ws_close: break;
 }
 free(command);
}
void ws_conn_free(ws_conn *connection) {
 struct ws_server *server = connection->server;
 if(connection->phase == ws_dead) return;
 if(connection->registered && webcurl_loop_remove(server->loop, connection->fd) != wc_ok) server_fail_loop(server);
 connection->registered = false;
 if(connection->ready && server->ready_count) server->ready_count--;
 connection->ready = false;
 if(connection->established) {
  ws_ws_remove(server, connection);
  server->callbacks.websocket_close(server->user_data, connection->id, connection->close_code == 0 ? 1006 : connection->close_code, connection->close_reason,
                                    connection->close_reason_len);
 }
 if(connection->response) ws_reply_abort(connection->response);
 free(connection->payload);
 connection->payload = nullptr;
 free(connection->body);
 connection->body = nullptr;
 free(connection->upgrade_text);
 connection->upgrade_text = nullptr;
 msg_list_free(connection->send_head);
 connection->send_head = nullptr;
 connection->send_tail = nullptr;
 gateway_ws_free(connection->ws);
 connection->ws = nullptr;
 http_server_free(connection->http);
 connection->http = nullptr;
 if(connection->previous) connection->previous->next = connection->next;
 else server->connections = connection->next;
 if(connection->next) connection->next->previous = connection->previous;
 connection->next = nullptr;
 connection->previous = nullptr;
 if(server->connection_count) server->connection_count--;
 connection->phase = ws_dead;
 connection->dead_next = server->dead;
 server->dead = connection;
}
static void ws_free_dead(struct ws_server *server) {
 while(server->dead) {
  ws_conn *next = server->dead->dead_next;
  free(server->dead);
  server->dead = next;
 }
}
void ws_set_interest(ws_conn *connection) {
 struct ws_server *server = connection->server;
 uint32_t wanted;
 switch(connection->phase) {
 case ws_http_reading:
 case ws_http_writing:
 case http_upgrading: wanted = connection->wait != 0 ? connection->wait : wc_readable; break;
 case ws_http_waiting: wanted = connection->paused ? 0 : wc_readable; break;
 case ws_open:
  wanted = wc_readable | connection->wait | connection->write_wait;
  if((connection->wait & wc_writable) && !(connection->write_wait & wc_readable)) wanted &= ~(uint32_t)wc_readable;
  break;
 case ws_dead:
 default: return;
 }
 if(!wanted) {
  if(connection->registered) {
   const webcurl_result result = webcurl_loop_remove(server->loop, connection->fd);
   connection->registered = false;
   if(result != wc_ok) {
    server_fail_loop(server);
    ws_conn_free(connection);
    return;
   }
  }
  connection->interest = 0;
  return;
 }
 if(connection->registered && wanted == connection->interest) return;
 const webcurl_result result = connection->registered ? webcurl_loop_modify(server->loop, connection->fd, (uint64_t)(uintptr_t)connection, wanted)
                                                      : webcurl_loop_add(server->loop, connection->fd, (uint64_t)(uintptr_t)connection, wanted);
 if(result != wc_ok) {
  ws_conn_free(connection);
  return;
 }
 connection->registered = true;
 connection->interest = wanted;
}
static bool ws_peer_closed(int fd) {
 char byte;
 ssize_t received;
 do { received = recv(fd, &byte, 1, MSG_PEEK); } while(received < 0 && errno == EINTR);
 if(received < 0) return errno != EAGAIN && errno != EWOULDBLOCK;
 return received == 0;
}
static void ws_conn_service(ws_conn *connection, uint32_t flags) {
 switch(connection->phase) {
 case ws_http_reading: ws_http_read(connection); break;
 case ws_http_waiting:
  if(flags & (wc_readable | wc_hangup | wc_error)) {
   if((flags & wc_error) || ws_peer_closed(connection->fd)) ws_conn_free(connection);
   else connection->paused = true;
  }
  break;
 case ws_http_writing:
 case http_upgrading: ws_http_write(connection); break;
 case ws_open: {
  const bool read_on_write = (connection->wait & wc_writable) != 0;
  const uint32_t read_interest = read_on_write ? wc_writable : wc_readable;
  if((!read_on_write && !flags && !connection->peer_closed) || (flags & (read_interest | wc_hangup | wc_error))) ws_ws_read(connection);
  if(connection->phase == ws_open) ws_ws_pump(connection);
  break;
 }
 case ws_dead:
 default: return;
 }
 if(connection->phase != ws_dead) ws_set_interest(connection);
}
static void ws_accept(struct ws_server *server) {
 for(unsigned int count = 0; count < 64; count++) {
  webcurl_result result;
  webcurl_stream *stream = listener_accept(server->listener, &result);
  if(!stream) return;
  ws_conn *connection = calloc(1, sizeof(*connection));
  if(!connection) {
   stream_free(stream);
   continue;
  }
  connection->http = http_server_create(stream, 32768, UINT64_MAX, 16384, 16384);
  if(!connection->http) {
   free(connection);
   continue;
  }
  connection->server = server;
  connection->fd = http_server_fd(connection->http);
  connection->phase = ws_http_reading;
  connection->wait = ws_wait_flag(result);
  connection->deadline_ms = deadline_after(ws_now_ms(), ws_idle_ms);
  connection->next = server->connections;
  if(server->connections) server->connections->previous = connection;
  server->connections = connection;
  server->connection_count++;
  ws_conn_service(connection, 0);
 }
}
static void ws_run_commands(struct ws_server *server) {
 for(unsigned int processed = 0; processed < 256; processed++) {
  ws_lock(server);
  ws_command *command = server->command_head;
  if(command) {
   server->command_head = command->next;
   if(!server->command_head) server->command_tail = nullptr;
   command->next = nullptr;
   server->command_count--;
   server->command_bytes = server->command_bytes >= command->accounted_bytes ? server->command_bytes - command->accounted_bytes : 0;
  }
  const bool stopping = server->stopping || server->destroyed;
  ws_unlock(server);
  if(!command) return;
  switch(command->kind) {
  case cmd_task:
   if(!stopping && command->data.task.callback) command->data.task.callback(command->data.task.user_data);
   if(command->data.task.destroy) command->data.task.destroy(command->data.task.user_data);
   break;
  case cmd_http_reply:
   ws_process_reply(command->data.http_reply.response, command->data.http_reply.payload);
   reply_release(command->data.http_reply.response);
   break;
  case cmd_ws_send: ws_process_send(server, command->data.ws_send.connection_id, command->data.ws_send.message); break;
  case cmd_ws_close: {
   ws_conn *connection = ws_ws_take(server, command->data.ws_close.connection_id);
   if(connection) ws_req_close(connection, command->data.ws_close.close_code, command->reason, command->data.ws_close.reason_length);
   break;
  }
  }
  free(command);
 }
}
static void ws_sweep(struct ws_server *server, int64_t now) {
 ws_conn *connection = server->connections;
 while(connection) {
  ws_conn *next = connection->next;
  switch(connection->phase) {
  case ws_http_reading:
  case ws_http_writing:
  case http_upgrading:
   if(now >= connection->deadline_ms) ws_conn_free(connection);
   break;
  case ws_open: ws_ws_tick(connection, now); break;
  case ws_http_waiting:
  case ws_dead:
  }
  if(connection->phase != ws_dead) ws_set_interest(connection);
  connection = next;
 }
}
static void ws_service_ready(struct ws_server *server) {
 ws_conn *connection = server->connections;
 while(connection && server->ready_count) {
  ws_conn *next = connection->next;
  if(connection->ready) {
   connection->ready = false;
   server->ready_count--;
   ws_conn_service(connection, 0);
  }
  connection = next;
 }
}
static void ws_begin_shutdown(struct ws_server *server) {
 static const char reason[] = "server shutting down";
 bool begin = false;
 ws_lock(server);
 if(!server->shutdown_started) {
  server->stopping = true;
  server->shutdown_started = true;
  server->shutdown_by_ms = deadline_after(ws_now_ms(), 2000);
  begin = true;
 }
 ws_unlock(server);
 if(!begin) return;
 server->callbacks.shutdown(server->user_data);
 ws_close_listener(server);
 for(ws_conn *connection = server->connections; connection != nullptr;) {
  ws_conn *next = connection->next;
  if(connection->phase == ws_open) ws_req_close(connection, 1001, (const uint8_t *)reason, sizeof(reason) - 1U);
  else ws_conn_free(connection);
  connection = next;
 }
 for(;;) {
  ws_lock(server);
  struct ws_reply *response = server->http_responses;
  ws_unlock(server);
  if(!response) break;
  ws_reply_abort(response);
 }
}
static void ws_destroy_conns(struct ws_server *server) {
 while(server->connections) ws_conn_free(server->connections);
 ws_free_dead(server);
}
static void ws_drop_commands(struct ws_server *server) {
 ws_lock(server);
 ws_command *commands = server->command_head;
 server->command_head = nullptr;
 server->command_tail = nullptr;
 server->command_count = 0;
 server->command_bytes = 0;
 ws_unlock(server);
 while(commands) {
  ws_command *next = commands->next;
  cmd_free(commands);
  commands = next;
 }
}
ws_result ws_server_run(ws_server *server) {
 ws_result status = ws_ok;
 webcurl_event events[128];
 ws_lock(server);
 const bool closed = server->destroyed || !server->loop;
 const bool already_running = server->running;
 if(!closed && !already_running) server->running = true;
 ws_unlock(server);
 if(closed) return ws_closed;
 if(already_running) return ws_bad_arg;
 server->next_sweep_ms = deadline_after(ws_now_ms(), 250);
 for(;;) {
  size_t count = 0;
  ws_lock(server);
  const bool stopping = server->stopping;
  const bool shutdown_started = server->shutdown_started;
  ws_unlock(server);
  if(stopping && !shutdown_started) ws_begin_shutdown(server);
  ws_run_commands(server);
  const int64_t now = ws_now_ms();
  const int64_t next_timer = ws_run_timers(server, now);
  if(now >= server->next_sweep_ms) {
   ws_sweep(server, now);
   server->next_sweep_ms = deadline_after(now, 250);
  }
  ws_service_ready(server);
  ws_free_dead(server);
  ws_lock(server);
  const bool loop_failed = server->loop_failed;
  ws_unlock(server);
  if(loop_failed) {
   status = ws_io_error;
   break;
  }
  ws_lock(server);
  const size_t queued = server->command_count;
  const int64_t shutdown_by = server->shutdown_by_ms;
  const bool draining = server->shutdown_started;
  ws_unlock(server);
  if(draining && !server->connection_count && !queued) break;
  if(draining && now >= shutdown_by) break;
  int64_t deadline = deadline_after(now, (int64_t)server->config.service_timeout_ms);
  if(next_timer < deadline) deadline = next_timer;
  if(server->next_sweep_ms < deadline) deadline = server->next_sweep_ms;
  if(draining && shutdown_by < deadline) deadline = shutdown_by;
  if(queued || server->ready_count) deadline = now;
  const webcurl_result result = webcurl_loop_wait(server->loop, events, _Countof(events), &count, deadline);
  if(result == wc_timeout) continue;
  if(result != wc_ok) {
   status = ws_io_error;
   ws_lock(server);
   server->stopping = true;
   ws_unlock(server);
   break;
  }
  for(size_t index = 0; index < count; index++) {
   if(!events[index].token) continue;
   if(events[index].token == 1) {
    if(server->listener != bad_socket) ws_accept(server);
    continue;
   }
   ws_conn *connection = (ws_conn *)(uintptr_t)events[index].token;
   if(connection->phase != ws_dead) ws_conn_service(connection, events[index].flags);
  }
  ws_free_dead(server);
 }
 ws_close_listener(server);
 ws_destroy_conns(server);
 ws_lock(server);
 if(server->loop_failed) status = ws_io_error;
 server->running = false;
 ws_unlock(server);
 return status;
}
void ws_server_stop(ws_server *server) {
 ws_lock(server);
 if(!server->destroyed) server->stopping = true;
 ws_unlock(server);
 ws_server_signal(server);
}
void ws_server_destroy(ws_server *server) {
 ws_lock(server);
 if(server->running) {
  server->stopping = true;
  ws_unlock(server);
  ws_server_signal(server);
  return;
 }
 if(server->destroyed) {
  ws_unlock(server);
  return;
 }
 server->stopping = true;
 ws_unlock(server);
 ws_close_listener(server);
 ws_destroy_conns(server);
 ws_lock(server);
 server->destroyed = true;
 webcurl_loop *loop = server->loop;
 server->loop = nullptr;
 ws_unlock(server);
 webcurl_loop_free(loop);
 ws_drop_commands(server);
 ws_drop_timers(server);
 ws_server_release(server);
}
ws_result ws_server_post(ws_server *server, ws_task_fn callback, void *user_data, ws_destroy_fn destroy) {
 ws_command *command = calloc(1, sizeof(*command));
 if(!command) return ws_oom;
 *command = (ws_command){.kind = cmd_task, .data.task = {.callback = callback, .user_data = user_data, .destroy = destroy}};
 ws_lock(server);
 const ws_result result = queue_locked(server, command, sizeof(*command));
 ws_unlock(server);
 if(result != ws_ok) free(command);
 return result;
}
ws_result reply_send(ws_reply *response, unsigned int status, const char *content_type, const void *body, size_t body_length) {
 struct ws_server *server = response->server;
 size_t allocated = 0;
 ws_result result;
 if(body_length > server->config.max_reply_size) return ws_too_large;
 ws_payload *payload = ws_payload_create(status, content_type, body, body_length, false, &allocated);
 ws_command *command = calloc(1, sizeof(*command));
 if(!payload || !command) {
  free(payload);
  free(command);
  return ws_oom;
 }
 const size_t command_bytes = sizeof(*command) + allocated;
 *command = (ws_command){.kind = cmd_http_reply, .data.http_reply = {.response = response, .payload = payload}};
 ws_lock(server);
 if(response->state != ws_reply_open) result = response->state == ws_reply_aborted ? ws_closed : ws_responded;
 else if(server->stopping || server->destroyed || !server->loop) result = ws_closed;
 else if(response->references == UINT_MAX) result = ws_queue_full;
 else if((result = queue_locked(server, command, command_bytes)) == ws_ok) {
  response->references++;
  response->state = ws_reply_queued;
 }
 ws_unlock(server);
 if(result != ws_ok) {
  free(payload);
  free(command);
 }
 return result;
}
static ws_conn *open_ws_locked(ws_server *server, uint64_t id) {
 if(server->stopping || server->destroyed || !server->loop) return nullptr;
 ws_conn *connection = ws_find_locked(server, id);
 return connection && connection->established && !connection->close_requested ? connection : nullptr;
}
ws_result ws_ws_send(ws_server *server, uint64_t connection_id, const void *payload, size_t payload_length, ws_ws_opcode opcode) {
 ws_command *command;
 ws_message *message;
 ws_result result;
 if(payload_length > server->config.ws_msg_max) return ws_too_large;
 const size_t message_bytes = sizeof(*message) + payload_length;
 const size_t command_bytes = sizeof(*command) + message_bytes;
 if(opcode == ws_text && !utf8_valid(payload, payload_length)) return ws_bad_arg;
 command = calloc(1, sizeof(*command));
 message = malloc(message_bytes);
 if(!command || !message) {
  free(command);
  free(message);
  return ws_oom;
 }
 *message = (ws_message){.length = payload_length, .accounted_bytes = message_bytes, .opcode = opcode};
 if(payload_length) memcpy(message->data, payload, payload_length);
 *command = (ws_command){.kind = cmd_ws_send, .data.ws_send = {.connection_id = connection_id, .message = message}};
 ws_lock(server);
 ws_conn *connection = open_ws_locked(server, connection_id);
 if(!connection) result = ws_closed;
 else if(connection->send_bytes > server->config.ws_backlog_max || message_bytes > server->config.ws_backlog_max - connection->send_bytes) result = ws_queue_full;
 else if((result = queue_locked(server, command, command_bytes)) == ws_ok) connection->send_bytes += message_bytes;
 ws_unlock(server);
 if(result != ws_ok) cmd_free(command);
 return result;
}
ws_result ws_ws_close(ws_server *server, uint64_t connection_id, uint16_t close_code, const void *reason, size_t reason_length) {
 ws_command *command;
 const size_t bytes = sizeof(*command) + reason_length;
 command = calloc(1, bytes);
 if(!command) return ws_oom;
 *command = (ws_command){.kind = cmd_ws_close, .data.ws_close = {.connection_id = connection_id, .close_code = close_code, .reason_length = reason_length}};
 if(reason_length) memcpy(command->reason, reason, reason_length);
 ws_lock(server);
 const ws_result result = open_ws_locked(server, connection_id) ? queue_locked(server, command, bytes) : ws_closed;
 ws_unlock(server);
 if(result != ws_ok) free(command);
 return result;
}
