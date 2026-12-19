// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "server.h"
#include "webcurl.h"
#include <stdlib.h>
#include <threads.h>
struct ws_server {
 mtx_t lock;
 ws_callbacks callbacks;
 void *user_data;
 webcurl_loop *loop;
 int listener;
 bool listener_on;
 unsigned int references;
 bool destroyed;
 bool stopping;
 bool loop_failed;
 bool running;
 ws_tick_fn tick;
 uint32_t tick_interval_ms;
 int64_t next_tick_ms;
 uint64_t next_conn_id;
 struct ws_command *command_head;
 struct ws_command *command_tail;
 size_t command_count;
 struct ws_conn *websocket_buckets[257];
 struct ws_conn *connections;
 size_t connection_count;
 size_t ready_count;
 struct ws_conn *dead;
 struct ws_reply *http_responses;
};
static inline void ws_lock(struct ws_server *server) { mtx_lock(&server->lock); }
static inline void ws_unlock(struct ws_server *server) { mtx_unlock(&server->lock); }
void ws_server_release(struct ws_server *server);
