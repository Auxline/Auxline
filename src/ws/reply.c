// SPDX-License-Identifier: Apache-2.0
#include "connection-state.h"
#include <limits.h>
struct ws_reply *ws_reply_create(struct ws_server *server, ws_conn *connection) {
 struct ws_reply *response = calloc(1, sizeof(*response));
 if(!response) return nullptr;
 ws_lock(server);
 if(server->destroyed || server->stopping || server->references == UINT_MAX) {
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
static void reply_unlink_locked(struct ws_reply *response) {
 if(!response->previous_next) return;
 *response->previous_next = response->next;
 if(response->next) response->next->previous_next = response->previous_next;
 response->next = nullptr;
 response->previous_next = nullptr;
}
static bool finished(ws_reply_state state) { return state == ws_reply_done || state == ws_reply_aborted; }
static void release_reply(ws_reply *response, bool terminal) {
 struct ws_server *server = response->server;
 ws_lock(server);
 const bool release = response->references != 0 && (terminal || response->references > 1 || finished(response->state)) && --response->references == 0;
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
 if(response->connection && response->connection->response == response) response->connection->response = nullptr;
 response->connection = nullptr;
 abort_fn callback = response->abort_callback;
 ws_destroy_fn destroy = response->abort_destroy;
 void *user_data = response->abort_user_data;
 response->abort_callback = nullptr;
 response->abort_destroy = nullptr;
 response->abort_user_data = nullptr;
 reply_unlink_locked(response);
 ws_unlock(server);
 if(aborting && callback) callback(user_data);
 if(destroy) destroy(user_data);
 release_reply(response, true);
}
void ws_reply_abort(struct ws_reply *response) { finish_reply(response, true); }
void ws_reply_done_cb(struct ws_reply *response) { finish_reply(response, false); }
bool reply_retain(ws_reply *response) {
 ws_lock(response->server);
 const bool retained = !finished(response->state) && response->references != UINT_MAX;
 if(retained) response->references++;
 ws_unlock(response->server);
 return retained;
}
void reply_release(ws_reply *response) { release_reply(response, false); }
ws_result reply_set_abort(ws_reply *response, abort_fn callback, void *user_data, ws_destroy_fn destroy) {
 ws_result result = ws_ok;
 ws_lock(response->server);
 if(response->state != ws_reply_open) {
  result = response->state == ws_reply_aborted ? ws_closed : ws_responded;
 } else if(response->abort_callback || response->abort_destroy) {
  result = ws_bad_arg;
 } else {
  response->abort_callback = callback;
  response->abort_user_data = user_data;
  response->abort_destroy = destroy;
 }
 ws_unlock(response->server);
 return result;
}
