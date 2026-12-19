// SPDX-License-Identifier: Apache-2.0
#include "../media.h"
#include <stdatomic.h>
#include <stdlib.h>
struct cancel_token {
 atomic_uint references;
 atomic_bool requested;
};
media_result cancel_create(cancel_token **out) {
 cancel_token *token = malloc(sizeof(*token));
 *out = token;
 if(!token) return result_oom;
 atomic_init(&token->references, 1);
 atomic_init(&token->requested, false);
 return result_ok;
}
void cancel_retain(cancel_token *token) {
 if(token) atomic_fetch_add_explicit(&token->references, 1, memory_order_relaxed);
}
void cancel_release(cancel_token *token) {
 if(token && atomic_fetch_sub_explicit(&token->references, 1, memory_order_acq_rel) == 1) free(token);
}
bool cancel_wanted(const cancel_token *token) { return token && atomic_load_explicit(&token->requested, memory_order_acquire); }
void cancel_request(cancel_token *token) {
 if(token) atomic_store_explicit(&token->requested, true, memory_order_release);
}
