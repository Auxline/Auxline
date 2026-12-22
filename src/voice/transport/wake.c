// SPDX-License-Identifier: Apache-2.0
#include "wake.h"
#include <stdatomic.h>
#include <stdlib.h>
struct voicewake {
 atomic_uint references;
 atomic_uint_fast64_t state;
 void (*ready)(voicewake *, bool);
 void *context;
};
voicewake *wake_create(void (*ready)(voicewake *, bool), void *context) {
 voicewake *signal = calloc(1, sizeof(*signal));
 if(!signal) return nullptr;
 atomic_init(&signal->state, 0);
 signal->ready = ready;
 signal->context = context;
 atomic_init(&signal->references, 1);
 return signal;
}
void wake_retain(voicewake *signal) { atomic_fetch_add_explicit(&signal->references, 1, memory_order_relaxed); }
void wake_free(voicewake *signal) {
 if(signal && atomic_fetch_sub_explicit(&signal->references, 1, memory_order_acq_rel) == 1) free(signal);
}
void *wake_ctx(const voicewake *signal) { return signal->context; }
void wake_unbind(voicewake *signal) { signal->context = nullptr; }
uint64_t wake_gen(const voicewake *signal) { return atomic_load_explicit(&signal->state, memory_order_acquire) >> 1U; }
bool wake_arm(voicewake *signal, uint64_t generation) { return (atomic_fetch_or_explicit(&signal->state, 1, memory_order_acq_rel) >> 1U) == generation; }
void wake_disarm(voicewake *signal) { atomic_fetch_and_explicit(&signal->state, ~UINT64_C(1), memory_order_relaxed); }
void wake_notify(voicewake *signal, bool now) {
 const uint64_t state = atomic_fetch_add_explicit(&signal->state, 2, memory_order_release);
 if(now || state & 1U) signal->ready(signal, now);
}
