// SPDX-License-Identifier: Apache-2.0
#include "resolver-state.h"
#include "ws/server.h"
static void dispatch_free(void *context) {
 resolver_task *task = context;
 atomic_fetch_sub_explicit(&task->resolver->pending, 1, memory_order_acq_rel);
 resolver_task_free(task);
}
static void dispatch_run(void *context) {
 resolver_task *task = context;
 if(atomic_load_explicit(&task->resolver->stopping, memory_order_acquire) || cancel_wanted(task->cancel)) return;
 task->completion(task->user_data, task->status, task->result, &task->error);
}
void resolver_run_task(resolver_slot *slot, resolver_task *task) {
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
 if(!post) resolver_task_free(task);
 else if(ws_server_post(resolver->server, dispatch_run, task, dispatch_free) != ws_ok) dispatch_free(task);
}
