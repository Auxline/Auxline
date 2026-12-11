// SPDX-License-Identifier: Apache-2.0
#include "resolver-state.h"
#include "../internal/cancel.h"
#include "../internal/source-url.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static constexpr size_t queue_cap = 256;
static void resolver_free(media_resolver *resolver) {
 cancel_release(resolver->shutdown_token);
 cnd_destroy(&resolver->ready);
 mtx_destroy(&resolver->mutex);
 free(resolver);
}
static void resolver_free_tasks(resolver_task *tasks) {
 while(tasks) {
  resolver_task *next = tasks->next;
  tasks->next = nullptr;
  resolver_task_free(tasks, true);
  tasks = next;
 }
}
static void resolver_rejected(media_resolver *resolver) {
 resolver_lock(resolver);
 ++resolver->rejected;
 resolver_unlock(resolver);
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
media_result resolver_stop(media_resolver *resolver) {
 resolver_lock(resolver);
 const bool was_stopping = atomic_exchange_explicit(&resolver->stopping, true, memory_order_release);
 resolver_task *cancelled = resolver->head;
 resolver->head = nullptr;
 resolver->tail = &resolver->head;
 resolver->cancelled_early += resolver->queued;
 resolver->queued = 0;
 resolver_unlock(resolver);
 if(!was_stopping) cancel_request(resolver->shutdown_token);
 cnd_broadcast(&resolver->ready);
 resolver_free_tasks(cancelled);
 for(; resolver->workers_joined < resolver->workers_started; ++resolver->workers_joined) thrd_join(resolver->workers[resolver->workers_joined], nullptr);
 return result_ok;
}
static int resolver_worker(void *context) {
 media_resolver *resolver = context;
 for(;;) {
  resolver_lock(resolver);
  while(!resolver->head && !resolver->stopping) (void)cnd_wait(&resolver->ready, &resolver->mutex);
  if(resolver->stopping) {
   resolver_unlock(resolver);
   break;
  }
  resolver_task *task = resolver->head;
  resolver->head = task->next;
  if(!resolver->head) resolver->tail = &resolver->head;
  task->next = nullptr;
  --resolver->queued;
  if(cancel_wanted(task->cancel)) {
   ++resolver->cancelled_early;
   resolver_unlock(resolver);
   resolver_task_free(task, true);
   continue;
  }
  ++resolver->active;
  resolver_unlock(resolver);
  resolver_run_task(resolver, task);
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
 const media_result cancel_status = cancel_create(&resolver->shutdown_token);
 if(cancel_status != result_ok) {
  resolver_free(resolver);
  return cancel_status;
 }
 for(size_t index = 0; index < _Countof(resolver->workers); ++index) {
  if(thrd_create(&resolver->workers[index], resolver_worker, resolver) != thrd_success) {
   resolver_release(resolver);
   return result_oom;
  }
  ++resolver->workers_started;
 }
 *out = resolver;
 return result_ok;
}
media_result resolver_resolve(media_resolver *resolver, strview identifier, cancel_token *cancel, resolver_done_fn completion, void *user_data, data_free_fn free_user_data) {
 if(!source_id_valid(identifier.data, identifier.size)) {
  resolver_rejected(resolver);
  return result_bad_arg;
 }
 if(cancel_wanted(cancel)) {
  resolver_rejected(resolver);
  return result_cancelled;
 }
 const struct sources_entry *source;
 const media_result check = catalog_match(resolver->catalog, identifier, &source);
 if(check != result_ok) {
  resolver_rejected(resolver);
  return check;
 }
 resolver_task *task = calloc(1, sizeof(*task));
 if(!task) return result_oom;
 task->identifier = identifier;
 task->source = source;
 task->cancel = cancel;
 cancel_retain(cancel);
 task->completion = completion;
 task->user_data = user_data;
 task->free_user_data = free_user_data;
 resolver_task *cancelled = nullptr;
 media_result status = result_ok;
 resolver_lock(resolver);
 const size_t pending = atomic_load_explicit(&resolver->pending, memory_order_relaxed);
 const size_t max_outstanding = _Countof(resolver->workers) + queue_cap;
 if(resolver->queued >= queue_cap || resolver->active + resolver->queued + pending >= max_outstanding) cancelled = prune_cancelled(resolver);
 const size_t outstanding = resolver->active + resolver->queued + pending;
 if(resolver->stopping || resolver->queued >= queue_cap || outstanding >= max_outstanding) {
  ++resolver->rejected;
  status = media_rejected;
 } else {
  *resolver->tail = task;
  resolver->tail = &task->next;
  ++resolver->queued;
  ++resolver->accepted;
  task = nullptr;
  cnd_signal(&resolver->ready);
 }
 resolver_unlock(resolver);
 resolver_free_tasks(cancelled);
 resolver_task_free(task, false);
 return status;
}
void resolver_snapshot_take(media_resolver *resolver, resolver_snapshot *snapshot) {
 resolver_lock(resolver);
 size_t queued = 0;
 size_t queued_cancelled = 0;
 for(const resolver_task *task = resolver->head; task != nullptr; task = task->next) {
  if(cancel_wanted(task->cancel)) ++queued_cancelled;
  else ++queued;
 }
 snapshot->workers = _Countof(resolver->workers);
 snapshot->active = resolver->active;
 snapshot->queued = queued;
 snapshot->queue_capacity = queue_cap;
 snapshot->accepted = resolver->accepted;
 snapshot->rejected = resolver->rejected;
 snapshot->processed = resolver->processed;
 snapshot->cancelled_early = resolver->cancelled_early + queued_cancelled;
 snapshot->pending_dispatch = atomic_load_explicit(&resolver->pending, memory_order_acquire);
 resolver_unlock(resolver);
}
media_result resolver_release(media_resolver *resolver) {
 if(!resolver) return result_ok;
 const media_result status = resolver_stop(resolver);
 if(status != result_ok) return status;
 if(atomic_load_explicit(&resolver->pending, memory_order_acquire)) return media_rejected;
 resolver_free(resolver);
 return result_ok;
}
