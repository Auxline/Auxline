// SPDX-License-Identifier: Apache-2.0
#include "listener.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void ws_set_error(char *error, size_t capacity, const char *message) { (void)snprintf(error, capacity, "%s", message); }
void ws_server_free(struct ws_server *server) {
 mtx_destroy(&server->lock);
 free(server);
}
void ws_close_listener(struct ws_server *server) {
 if(server->listener == bad_socket) return;
 if(server->listener_on && server->loop && webcurl_loop_remove(server->loop, server->listener) != wc_ok) server_fail_loop(server);
 server->listener_on = false;
 socket_close(server->listener);
 server->listener = bad_socket;
}
static bool ws_open_listener(struct ws_server *server, const char *host, uint16_t port, char *error, size_t error_capacity) {
 webcurl_url url = {.port = port, .ipv6 = strchr(host, ':') != nullptr};
 webcurl_address address;
 size_t count = 0;
 webcurl_result result;
 const size_t length = strlen(host);
 if(length <= url_host_max) memcpy(url.host, host, length + 1U);
 if(length > url_host_max || webcurl_url_resolve(&url, nullptr, &address, 1, &count) != wc_ok || !count) {
  ws_set_error(error, error_capacity, "unable to resolve bind address");
  return false;
 }
 server->listener = listener_open((const struct sockaddr *)&address.address, address.length, SOMAXCONN, &result);
 if(server->listener == bad_socket) {
  ws_set_error(error, error_capacity, "unable to bind listening socket");
  return false;
 }
 if(webcurl_loop_add(server->loop, server->listener, 1, wc_readable) != wc_ok) {
  ws_set_error(error, error_capacity, "unable to register listening socket");
  return false;
 }
 server->listener_on = true;
 return true;
}
static void ws_server_dispose(struct ws_server *server) {
 ws_close_listener(server);
 webcurl_loop_free(server->loop);
 ws_server_free(server);
}
ws_result ws_server_create(const char *host, uint16_t port, const ws_callbacks *callbacks, void *user_data, ws_server **out_server, char *error, size_t error_capacity) {
 *out_server = nullptr;
 struct ws_server *server = calloc(1, sizeof(*server));
 if(!server) {
  ws_set_error(error, error_capacity, "unable to allocate server state");
  return ws_oom;
 }
 *server = (struct ws_server){.callbacks = *callbacks, .user_data = user_data, .listener = bad_socket, .references = 1, .next_conn_id = 1, .next_timer_id = 1};
 mtx_init(&server->lock, mtx_plain);
 server->loop = webcurl_loop_create();
 if(!server->loop) {
  ws_set_error(error, error_capacity, "unable to create event loop");
  ws_server_dispose(server);
  return ws_io_error;
 }
 if(!ws_open_listener(server, host, port, error, error_capacity)) {
  ws_server_dispose(server);
  return ws_io_error;
 }
 *out_server = server;
 if(error && error_capacity) error[0] = '\0';
 return ws_ok;
}
