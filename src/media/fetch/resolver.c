// SPDX-License-Identifier: Apache-2.0
#include "resolver-state.h"
#include "../internal/source-url.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <threads.h>
static constexpr size_t queue_cap = 256;
static void resolver_free(media_resolver *resolver) {
 cnd_destroy(&resolver->ready);
 mtx_destroy(&resolver->mutex);
 free(resolver);
}
static void resolver_free_tasks(resolver_task *tasks) {
 while(tasks) {
  resolver_task *next = tasks->next;
  resolver_task_free(tasks);
  tasks = next;
 }
}
static void resolver_rejected(media_resolver *resolver) {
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
 resolver_free_tasks(cancelled);
 for(size_t i = 0; i < resolver->workers_started; ++i) thrd_join(resolver->workers[i].thread, nullptr);
 resolver->workers_started = 0;
}
static int resolver_worker(void *context) {
 resolver_slot *slot = context;
 media_resolver *resolver = slot->resolver;
 for(;;) {
  mtx_lock(&resolver->mutex);
  while(!resolver->head && !atomic_load_explicit(&resolver->stopping, memory_order_acquire)) (void)cnd_wait(&resolver->ready, &resolver->mutex);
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
   resolver_task_free(task);
   continue;
  }
  ++resolver->active;
  slot->active = task->cancel;
  mtx_unlock(&resolver->mutex);
  resolver_run_task(slot, task);
 }
 return 0;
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
 for(size_t index = 0; index < _Countof(resolver->workers); ++index) {
  resolver_slot *slot = &resolver->workers[index];
  slot->resolver = resolver;
  if(thrd_create(&slot->thread, resolver_worker, slot) != thrd_success) {
   resolver_release(resolver);
   return result_oom;
  }
  ++resolver->workers_started;
 }
 *out = resolver;
 return result_ok;
}
media_result resolver_resolve(media_resolver *resolver, strview identifier, cancel_token *cancel, resolver_done_fn completion, void *user_data, data_free_fn free_user_data) {
 const struct sources_entry *source;
 media_result status = result_bad_arg;
 if(source_id_valid(identifier.data, identifier.size)) status = cancel_wanted(cancel) ? result_cancelled : catalog_match(resolver->catalog, identifier, &source);
 if(status != result_ok) {
  resolver_rejected(resolver);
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
  cnd_signal(&resolver->ready);
 }
 mtx_unlock(&resolver->mutex);
 resolver_free_tasks(cancelled);
 free(task);
 return status;
}
void resolver_snapshot_take(media_resolver *resolver, resolver_snapshot *snapshot) {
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
