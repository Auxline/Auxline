// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../text.h"
#include <stdatomic.h>
#include <stdint.h>
typedef struct wake {
 atomic_uint_fast64_t state;
 void (*ready)(struct wake *w, bool now);
} wake;
static inline uint64_t wakegen(const wake *w) { return atomic_load_explicit(&w->state, memory_order_acquire) >> 1; }
static inline bool wakearm(wake *w, uint64_t gen) { return atomic_fetch_or_explicit(&w->state, 1, memory_order_acq_rel) >> 1 == gen; }
static inline void wakedisarm(wake *w) { atomic_fetch_and_explicit(&w->state, ~UINT64_C(1), memory_order_relaxed); }
static inline void wakenotify(wake *w, bool now) {
 if(atomic_fetch_add_explicit(&w->state, 2, memory_order_release) & 1 || now) w->ready(w, now);
}
typedef struct voiceconn voiceconn;
typedef struct voicecreds { strview user, guild, channel, session, token, endpoint; } voicecreds;
typedef struct stutterlog {
 int64_t position_ms, end_ms, max_ms;
 uint64_t count;
} stutterlog;
typedef struct voicestat {
 const char *fault;
 uint64_t sent, lost;
 int64_t end_ms, ping_ms;
 size_t queued;
 uint32_t rev;
 uint16_t closecode;
 bool ready, waitdave, full;
 stutterlog stutter;
} voicestat;
typedef struct packettotals { uint64_t sent, lost; } packettotals;
packettotals voicetotals(void);
[[nodiscard]] voiceconn *voiceopen(wake *w);
bool voicedial(voiceconn *v, const voicecreds *c);
void voicehangup(voiceconn *v);
bool voiceclosed(voiceconn *v);
void voicefree(voiceconn *v);
voicestat voicestats(voiceconn *v);
bool voicepush(voiceconn *v, strview opus, int64_t end_ms, bool watch);
void voiceclear(voiceconn *v);
void voiceguard(voiceconn *v, unsigned ms);
void voicepause(voiceconn *v, bool paused);
stutterlog stuttered(voiceconn *v);
bool voicedead(uint16_t code);
[[nodiscard]] const char *voicewhy(uint16_t code);
