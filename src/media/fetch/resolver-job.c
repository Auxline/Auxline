// SPDX-License-Identifier: Apache-2.0
#include "resolver-state.h"
#include "../internal/cancel.h"
#include "ws/server.h"
static void dispatch_free(void *context) {
 resolver_task *task = context;
 atomic_fetch_sub_explicit(&task->resolver->pending, 1, memory_order_acq_rel);
 resolver_task_free(task, true);
}
static void dispatch_run(void *context) {
 resolver_task *task = context;
 if(atomic_load_explicit(&task->resolver->stopping, memory_order_acquire) || cancel_wanted(task->cancel)) return;
 media_load_result *result = task->result;
 task->result = nullptr;
 task->completion(task->user_data, task->status, result, &task->error);
}
static void request_cancel(void *context) { cancel_request(context); }
void resolver_run_task(media_resolver *resolver, resolver_task *task) {
 task->resolver = resolver;
 cancel_token *operation;
 task->status = cancel_create(&operation);
 if(task->status == result_ok) {
  cancel_sub shutdown = {}, client = {};
  cancel_subscribe(resolver->shutdown_token, request_cancel, operation, &shutdown);
  if(task->cancel) cancel_subscribe(task->cancel, request_cancel, operation, &client);
  task->status = catalog_load(resolver->catalog, task->source, task->identifier, operation, &task->result, &task->error);
  cancel_unsubscribe(&client);
  cancel_unsubscribe(&shutdown);
  cancel_release(operation);
 } else {
  task->error = (media_error_view){.code = error_internal, .detail = text_from(task->status == result_oom ? "out of memory" : "resolver operation failed")};
 }
 resolver_lock(resolver);
 --resolver->active;
 ++resolver->processed;
 const bool post = !atomic_load_explicit(&resolver->stopping, memory_order_acquire) && !cancel_wanted(task->cancel);
 if(post) (void)atomic_fetch_add_explicit(&resolver->pending, 1, memory_order_relaxed);
 resolver_unlock(resolver);
 if(!post) resolver_task_free(task, true);
 else if(ws_server_post(resolver->server, dispatch_run, task, dispatch_free) != ws_ok) dispatch_free(task);
}
