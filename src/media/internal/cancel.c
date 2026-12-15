// SPDX-License-Identifier: Apache-2.0
#include "cancel.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <threads.h>
struct cancel_token {
 atomic_uint references;
 atomic_bool requested;
 mtx_t mutex;
 cancel_sub *subscriptions;
};
media_result cancel_create(cancel_token **out) {
 cancel_token *token;
 *out = nullptr;
 token = calloc(1, sizeof(*token));
 if(!token) return result_oom;
 const int mutex_status = mtx_init(&token->mutex, mtx_plain);
 if(mutex_status != thrd_success) {
  free(token);
  return mutex_status == thrd_nomem ? result_oom : internal_error;
 }
 atomic_init(&token->references, 1);
 atomic_init(&token->requested, false);
 *out = token;
 return result_ok;
}
void cancel_retain(cancel_token *token) {
 if(token) atomic_fetch_add_explicit(&token->references, 1, memory_order_relaxed);
}
void cancel_release(cancel_token *token) {
 if(!token || atomic_fetch_sub_explicit(&token->references, 1, memory_order_acq_rel) != 1) return;
 mtx_destroy(&token->mutex);
 free(token);
}
bool cancel_wanted(const cancel_token *token) { return token != nullptr && atomic_load_explicit(&token->requested, memory_order_acquire); }
void cancel_subscribe(cancel_token *token, cancel_callback callback, void *context, cancel_sub *subscription) {
 subscription->token = token;
 subscription->callback = callback;
 subscription->context = context;
 subscription->next = nullptr;
 subscription->registered = false;
 atomic_init(&subscription->dispatching, false);
 cancel_retain(token);
 mtx_lock(&token->mutex);
 if(atomic_load_explicit(&token->requested, memory_order_acquire)) {
  mtx_unlock(&token->mutex);
  callback(context);
  return;
 }
 subscription->registered = true;
 subscription->next = token->subscriptions;
 token->subscriptions = subscription;
 mtx_unlock(&token->mutex);
}
void cancel_unsubscribe(cancel_sub *subscription) {
 cancel_token *token = subscription->token;
 if(!token) return;
 mtx_lock(&token->mutex);
 if(subscription->registered) {
  cancel_sub **link = &token->subscriptions;
  while(*link != subscription) link = &(*link)->next;
  *link = subscription->next;
  subscription->next = nullptr;
  subscription->registered = false;
 }
 mtx_unlock(&token->mutex);
 while(atomic_load_explicit(&subscription->dispatching, memory_order_acquire)) thrd_yield();
 subscription->token = nullptr;
 cancel_release(token);
}
void cancel_request(cancel_token *token) {
 cancel_sub *subscriptions;
 if(!token) return;
 cancel_retain(token);
 if(atomic_exchange_explicit(&token->requested, true, memory_order_acq_rel)) {
  cancel_release(token);
  return;
 }
 mtx_lock(&token->mutex);
 subscriptions = token->subscriptions;
 token->subscriptions = nullptr;
 for(cancel_sub *current = subscriptions; current != nullptr; current = current->next) {
  current->registered = false;
  atomic_store_explicit(&current->dispatching, true, memory_order_release);
 }
 mtx_unlock(&token->mutex);
 while(subscriptions) {
  cancel_sub *next = subscriptions->next;
  subscriptions->next = nullptr;
  subscriptions->callback(subscriptions->context);
  atomic_store_explicit(&subscriptions->dispatching, false, memory_order_release);
  subscriptions = next;
 }
 cancel_release(token);
}
