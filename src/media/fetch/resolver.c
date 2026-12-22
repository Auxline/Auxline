// SPDX-License-Identifier: Apache-2.0
#include "internal/url.h"
#include "catalog-state.h"
#include "ws/server.h"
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
typedef struct resolver_slot {
 media_resolver *resolver;
 cancel_token *active;
 thrd_t thread;
} resolver_slot;
struct media_resolver {
 media_catalog *catalog;
 struct ws_server *server;
 size_t workers_started;
 mtx_t mutex;
 cnd_t ready;
 atomic_bool stopping;
 atomic_size_t pending;
 resolver_task *head;
 resolver_task **tail;
 size_t queued;
 size_t active;
 size_t idle;
 uint64_t accepted;
 uint64_t rejected;
 uint64_t processed;
 uint64_t cancelled_early;
 resolver_slot workers[64];
};
static inline void freetask(resolver_task *task) {
 results_free(task->result);
 cancel_release(task->cancel);
 task->free_user_data(task->user_data);
 free(task);
}
static void dispatch_free(void *context) {
 resolver_task *task = context;
 atomic_fetch_sub_explicit(&task->resolver->pending, 1, memory_order_acq_rel);
 freetask(task);
}
static void dispatch_run(void *context) {
 resolver_task *task = context;
 if(atomic_load_explicit(&task->resolver->stopping, memory_order_acquire) || cancel_wanted(task->cancel)) return;
 task->completion(task->user_data, task->status, task->result, &task->error);
}
static void runtask(resolver_slot *slot, resolver_task *task) {
 media_resolver *resolver = slot->resolver;
 task->resolver = resolver;
 task->status = catalog_load(task->source, task->identifier, task->cancel, &task->result, &task->error);
 mtx_lock(&resolver->mutex);
 slot->active = nullptr;
 --resolver->active;
 ++resolver->processed;
 const bool post = !atomic_load_explicit(&resolver->stopping, memory_order_acquire) && !cancel_wanted(task->cancel);
 if(post) (void)atomic_fetch_add_explicit(&resolver->pending, 1, memory_order_relaxed);
 mtx_unlock(&resolver->mutex);
 if(!post) freetask(task);
 else if(ws_server_post(resolver->server, dispatch_run, task, dispatch_free) != ws_ok) dispatch_free(task);
}
static constexpr size_t queue_cap = 256;
static void resolver_free(media_resolver *resolver) {
 cnd_destroy(&resolver->ready);
 mtx_destroy(&resolver->mutex);
 free(resolver);
}
static void freetasks(resolver_task *tasks) {
 while(tasks) {
  resolver_task *next = tasks->next;
  freetask(tasks);
  tasks = next;
 }
}
static void jobrefused(media_resolver *resolver) {
 mtx_lock(&resolver->mutex);
 ++resolver->rejected;
 mtx_unlock(&resolver->mutex);
}
static resolver_task *prune_cancelled(media_resolver *resolver) {
 resolver_task *cancelled = nullptr;
 resolver_task **link = &resolver->head;
 while(*link) {
  resolver_task *task = *link;
  if(!cancel_wanted(task->cancel)) {
   link = &task->next;
   continue;
  }
  *link = task->next;
  task->next = cancelled;
  cancelled = task;
  --resolver->queued;
  ++resolver->cancelled_early;
 }
 resolver->tail = link;
 return cancelled;
}
void resolver_stop(media_resolver *resolver) {
 if(!resolver->workers_started) return;
 mtx_lock(&resolver->mutex);
 atomic_store_explicit(&resolver->stopping, true, memory_order_release);
 resolver_task *cancelled = resolver->head;
 resolver->head = nullptr;
 resolver->tail = &resolver->head;
 resolver->cancelled_early += resolver->queued;
 resolver->queued = 0;
 for(size_t i = 0; i < resolver->workers_started; ++i) cancel_request(resolver->workers[i].active);
 mtx_unlock(&resolver->mutex);
 cnd_broadcast(&resolver->ready);
 freetasks(cancelled);
 for(size_t i = 0; i < resolver->workers_started; ++i) thrd_join(resolver->workers[i].thread, nullptr);
 resolver->workers_started = 0;
}
static int resolver_worker(void *context) {
 resolver_slot *slot = context;
 media_resolver *resolver = slot->resolver;
 for(;;) {
  mtx_lock(&resolver->mutex);
  ++resolver->idle;
  while(!resolver->head && !atomic_load_explicit(&resolver->stopping, memory_order_acquire)) (void)cnd_wait(&resolver->ready, &resolver->mutex);
  --resolver->idle;
  if(atomic_load_explicit(&resolver->stopping, memory_order_acquire)) {
   mtx_unlock(&resolver->mutex);
   break;
  }
  resolver_task *task = resolver->head;
  resolver->head = task->next;
  if(!resolver->head) resolver->tail = &resolver->head;
  --resolver->queued;
  if(cancel_wanted(task->cancel)) {
   ++resolver->cancelled_early;
   mtx_unlock(&resolver->mutex);
   freetask(task);
   continue;
  }
  ++resolver->active;
  slot->active = task->cancel;
  mtx_unlock(&resolver->mutex);
  runtask(slot, task);
 }
 return 0;
}
static bool addworker(media_resolver *resolver) {
 resolver_slot *slot = &resolver->workers[resolver->workers_started];
 slot->resolver = resolver;
 if(thrd_create(&slot->thread, resolver_worker, slot) != thrd_success) return false;
 ++resolver->workers_started;
 return true;
}
media_result resolver_create(media_catalog *catalog, struct ws_server *server, media_resolver **out) {
 *out = nullptr;
 media_resolver *resolver = calloc(1, sizeof(*resolver));
 if(!resolver) return result_oom;
 atomic_init(&resolver->stopping, false);
 atomic_init(&resolver->pending, 0);
 resolver->catalog = catalog;
 resolver->server = server;
 resolver->tail = &resolver->head;
 mtx_init(&resolver->mutex, mtx_plain);
 cnd_init(&resolver->ready);
 if(!addworker(resolver)) {
  resolver_free(resolver);
  return result_oom;
 }
 *out = resolver;
 return result_ok;
}
media_result resolver_resolve(media_resolver *resolver, strview identifier, cancel_token *cancel, resolver_done_fn completion, void *user_data, data_free_fn free_user_data) {
 const struct sources_entry *source;
 media_result status = result_bad_arg;
 if(source_id_valid(identifier.data, identifier.size)) status = cancel_wanted(cancel) ? result_cancelled : catalog_match(resolver->catalog, identifier, &source);
 if(status != result_ok) {
  jobrefused(resolver);
  return status;
 }
 resolver_task *task = calloc(1, sizeof(*task));
 if(!task) return result_oom;
 task->identifier = identifier;
 task->source = source;
 task->cancel = cancel;
 task->completion = completion;
 task->user_data = user_data;
 task->free_user_data = free_user_data;
 resolver_task *cancelled = nullptr;
 mtx_lock(&resolver->mutex);
 const size_t pending = atomic_load_explicit(&resolver->pending, memory_order_relaxed);
 const size_t max_outstanding = _Countof(resolver->workers) + queue_cap;
 if(resolver->queued >= queue_cap || resolver->active + resolver->queued + pending >= max_outstanding) cancelled = prune_cancelled(resolver);
 const size_t outstanding = resolver->active + resolver->queued + pending;
 if(atomic_load_explicit(&resolver->stopping, memory_order_acquire) || resolver->queued >= queue_cap || outstanding >= max_outstanding) {
  ++resolver->rejected;
  status = media_rejected;
 } else {
  cancel_retain(cancel);
  *resolver->tail = task;
  resolver->tail = &task->next;
  ++resolver->queued;
  ++resolver->accepted;
  task = nullptr;
  if(resolver->idle < resolver->queued && resolver->workers_started < _Countof(resolver->workers)) addworker(resolver);
  cnd_signal(&resolver->ready);
 }
 mtx_unlock(&resolver->mutex);
 freetasks(cancelled);
 free(task);
 return status;
}
void takesnap(media_resolver *resolver, resolver_snapshot *snapshot) {
 mtx_lock(&resolver->mutex);
 size_t queued_cancelled = 0;
 for(const resolver_task *task = resolver->head; task; task = task->next)
  if(cancel_wanted(task->cancel)) ++queued_cancelled;
 snapshot->workers = _Countof(resolver->workers);
 snapshot->active = resolver->active;
 snapshot->queued = resolver->queued - queued_cancelled;
 snapshot->queue_capacity = queue_cap;
 snapshot->accepted = resolver->accepted;
 snapshot->rejected = resolver->rejected;
 snapshot->processed = resolver->processed;
 snapshot->cancelled_early = resolver->cancelled_early + queued_cancelled;
 snapshot->pending_dispatch = atomic_load_explicit(&resolver->pending, memory_order_acquire);
 mtx_unlock(&resolver->mutex);
}
media_result resolver_release(media_resolver *resolver) {
 if(!resolver) return result_ok;
 resolver_stop(resolver);
 if(atomic_load_explicit(&resolver->pending, memory_order_acquire)) return media_rejected;
 resolver_free(resolver);
 return result_ok;
}
