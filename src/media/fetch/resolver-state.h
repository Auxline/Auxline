// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "catalog-state.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <threads.h>
typedef struct resolver_task {
 struct resolver_task *next;
 media_resolver *resolver;
 media_load_result *result;
 media_result status;
 media_error_view error;
 strview identifier;
 const struct sources_entry *source;
 cancel_token *cancel;
 resolver_done_fn completion;
 void *user_data;
 data_free_fn free_user_data;
} resolver_task;
struct media_resolver {
 media_catalog *catalog;
 struct ws_server *server;
 size_t workers_started, workers_joined;
 mtx_t mutex;
 cnd_t ready;
 atomic_bool stopping;
 atomic_size_t pending;
 resolver_task *head;
 resolver_task **tail;
 size_t queued;
 size_t active;
 uint64_t accepted;
 uint64_t rejected;
 uint64_t processed;
 uint64_t cancelled_early;
 cancel_token *shutdown_token;
 thrd_t workers[64];
};
static inline void resolver_lock(media_resolver *resolver) { mtx_lock(&resolver->mutex); }
static inline void resolver_unlock(media_resolver *resolver) { mtx_unlock(&resolver->mutex); }
static inline void resolver_task_free(resolver_task *task, bool free_user_data) {
 if(!task) return;
 results_free(task->result);
 cancel_release(task->cancel);
 if(free_user_data && task->free_user_data) task->free_user_data(task->user_data);
 free(task);
}
void resolver_run_task(media_resolver *resolver, resolver_task *task);
