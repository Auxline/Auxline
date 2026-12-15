// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media.h"
#include <stdatomic.h>
typedef void (*cancel_callback)(void *context);
typedef struct cancel_sub {
 cancel_token *token;
 cancel_callback callback;
 void *context;
 struct cancel_sub *next;
 atomic_bool dispatching;
 bool registered;
} cancel_sub;
void cancel_retain(cancel_token *token);
void cancel_subscribe(cancel_token *token, cancel_callback callback, void *context, cancel_sub *subscription);
void cancel_unsubscribe(cancel_sub *subscription);
