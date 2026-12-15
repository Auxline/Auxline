// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "server-state.h"
static inline void server_fail_loop(struct ws_server *server) {
 ws_lock(server);
 server->loop_failed = true;
 server->stopping = true;
 ws_unlock(server);
}
void ws_server_free(struct ws_server *server);
void ws_close_listener(struct ws_server *server);
