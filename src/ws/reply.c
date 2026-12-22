// SPDX-License-Identifier: Apache-2.0
#include "conn.h"
#include <stdlib.h>
#include <string.h>
ws_payload *ws_payload_create(unsigned int status, const char *content_type, const void *body, size_t body_length, bool close_connection) {
 const size_t mime_len = strlen(content_type);
 ws_payload *payload = malloc(sizeof(ws_payload) + mime_len + body_length);
 if(!payload) return nullptr;
 payload->status = status;
 payload->close_connection = close_connection;
 memcpy(payload->storage, content_type, mime_len);
 payload->mime = (webcurl_bytes){payload->storage, mime_len};
 uint8_t *cursor = payload->storage + mime_len;
 if(body_length) memcpy(cursor, body, body_length);
 payload->body = (webcurl_bytes){body_length == 0 ? nullptr : cursor, body_length};
 return payload;
}
struct ws_reply *ws_reply_create(struct ws_server *server, ws_conn *connection) {
 struct ws_reply *response = calloc(1, sizeof(*response));
 if(!response) return nullptr;
 ws_lock(server);
 if(server->stopping) {
  ws_unlock(server);
  free(response);
  return nullptr;
 }
 server->references++;
 *response =
 (struct ws_reply){.server = server, .connection = connection, .references = 1, .state = ws_reply_open, .next = server->http_responses, .previous_next = &server->http_responses};
 if(response->next) response->next->previous_next = &response->next;
 server->http_responses = response;
 ws_unlock(server);
 return response;
}
static bool finished(ws_reply_state state) { return state == ws_reply_done || state == ws_reply_aborted; }
void reply_release(ws_reply *response) {
 struct ws_server *server = response->server;
 ws_lock(server);
 const bool release = --response->references == 0;
 ws_unlock(server);
 if(release) {
  free(response);
  ws_server_release(server);
 }
}
static void finish_reply(ws_reply *response, bool aborting) {
 struct ws_server *server = response->server;
 ws_lock(server);
 if(aborting ? finished(response->state) : response->state != ws_reply_writing) {
  ws_unlock(server);
  return;
 }
 response->state = aborting ? ws_reply_aborted : ws_reply_done;
 response->connection->response = nullptr;
 *response->previous_next = response->next;
 if(response->next) response->next->previous_next = response->previous_next;
 ws_unlock(server);
 if(aborting && response->abort_callback) response->abort_callback(response->abort_user_data);
 if(response->abort_destroy) response->abort_destroy(response->abort_user_data);
 reply_release(response);
}
void ws_reply_abort(struct ws_reply *response) { finish_reply(response, true); }
void ws_reply_done_cb(struct ws_reply *response) { finish_reply(response, false); }
bool reply_retain(ws_reply *response) {
 ws_lock(response->server);
 const bool retained = !finished(response->state);
 if(retained) response->references++;
 ws_unlock(response->server);
 return retained;
}
ws_result reply_set_abort(ws_reply *response, abort_fn callback, void *user_data, ws_destroy_fn destroy) {
 ws_result result = ws_ok;
 ws_lock(response->server);
 if(response->state != ws_reply_open) {
  result = response->state == ws_reply_aborted ? ws_closed : ws_responded;
 } else {
  response->abort_callback = callback;
  response->abort_user_data = user_data;
  response->abort_destroy = destroy;
 }
 ws_unlock(response->server);
 return result;
}
