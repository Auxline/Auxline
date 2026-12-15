// SPDX-License-Identifier: Apache-2.0
#include "wake-signal.h"
#include <limits.h>
#include <stdatomic.h>
#include <stdlib.h>
struct voice_wake_signal {
 atomic_uint references;
 atomic_uint_fast64_t state;
 void (*ready)(VoiceWakeSignal *);
 void *context;
};
VoiceWakeSignal *wake_create(void (*ready)(VoiceWakeSignal *), void *context) {
 VoiceWakeSignal *signal = calloc(1, sizeof(*signal));
 if(!signal) return nullptr;
 atomic_init(&signal->state, 0);
 signal->ready = ready;
 signal->context = context;
 atomic_init(&signal->references, 1);
 return signal;
}
bool wake_retain(VoiceWakeSignal *signal) {
 unsigned references = atomic_load_explicit(&signal->references, memory_order_relaxed);
 for(;;) {
  if(references == UINT_MAX) return false;
  if(atomic_compare_exchange_weak_explicit(&signal->references, &references, references + 1U, memory_order_relaxed, memory_order_relaxed)) return true;
 }
}
void wake_free(VoiceWakeSignal *signal) {
 if(signal && atomic_fetch_sub_explicit(&signal->references, 1, memory_order_acq_rel) == 1) free(signal);
}
void *wake_ctx(const VoiceWakeSignal *signal) { return signal->context; }
void wake_unbind(VoiceWakeSignal *signal) { signal->context = nullptr; }
uint64_t wake_gen(const VoiceWakeSignal *signal) { return atomic_load_explicit(&signal->state, memory_order_acquire) >> 1U; }
bool wake_arm(VoiceWakeSignal *signal, uint64_t generation) { return (atomic_fetch_or_explicit(&signal->state, 1, memory_order_acq_rel) >> 1U) == generation; }
void wake_disarm(VoiceWakeSignal *signal) { atomic_fetch_and_explicit(&signal->state, ~UINT64_C(1), memory_order_relaxed); }
void wake_notify(VoiceWakeSignal *signal) {
 const uint64_t state = atomic_fetch_add_explicit(&signal->state, 2, memory_order_release);
 if((state & 1U)) signal->ready(signal);
}
