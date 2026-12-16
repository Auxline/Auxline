// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "server.h"
#include "webcurl.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <threads.h>
static constexpr size_t ws_message_max = 64U * 1024U;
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
 bool shutdown_started;
 int64_t shutdown_by_ms;
 int64_t next_sweep_ms;
 uint64_t next_conn_id;
 uint64_t next_timer_id;
 struct ws_command *command_head;
 struct ws_command *command_tail;
 size_t command_count;
 size_t command_bytes;
 struct ws_conn *websocket_buckets[257];
 struct ws_conn *connections;
 size_t connection_count;
 size_t ready_count;
 struct ws_conn *dead;
 struct ws_reply *http_responses;
 struct ws_timer *timers;
};
static inline void ws_lock(struct ws_server *server) { mtx_lock(&server->lock); }
static inline void ws_unlock(struct ws_server *server) { mtx_unlock(&server->lock); }
static inline int64_t ws_now_ms(void) {
 const int64_t now = webcurl_now_ms();
 return now < 0 ? 0 : now;
}
static inline int64_t deadline_after(int64_t now_ms, int64_t delay_ms) {
 int64_t deadline;
 return ckd_add(&deadline, now_ms, delay_ms) ? INT64_MAX : deadline;
}
void ws_server_release(struct ws_server *server);
void ws_server_signal(struct ws_server *server);
int64_t ws_run_timers(struct ws_server *server, int64_t now);
void ws_drop_timers(struct ws_server *server);
