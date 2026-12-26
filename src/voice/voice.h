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
static inline void wakeoff(wake *w) { atomic_fetch_and_explicit(&w->state, ~UINT64_C(1), memory_order_relaxed); }
static inline void wakeup(wake *w, bool now) {
 if(atomic_fetch_add_explicit(&w->state, 2, memory_order_release) & 1 || now) w->ready(w, now);
}
typedef struct vconn vconn;
typedef struct vstate {
 atomic_uint refs;
 strview token, session, endpoint, channel;
} vstate;
typedef struct vstatus {
 bool ready, waitdave;
 uint16_t closecode;
 int64_t pingms;
 const char *fault;
} vstatus;
typedef struct stutlog {
 int64_t posms, endms, maxms;
 uint64_t count;
} stutlog;
typedef struct vstat {
 vstatus status;
 uint64_t sent, lost;
 int64_t endms;
 size_t queued, room;
 uint32_t rev;
 stutlog stutter;
} vstat;
typedef struct pkttotals { uint64_t sent, lost; } pkttotals;
pkttotals vtotals(void);
[[nodiscard]] vconn *vopen(wake *w);
void vdial(vconn *v, strview user, const char *guild, const vstate *to);
void vhangup(vconn *v);
bool vclosed(vconn *v);
void vfree(vconn *v);
vstat vstats(vconn *v);
void vpush(vconn *v, strview opus, int64_t endms);
void vclear(vconn *v);
int vtail(vconn *v);
void vpause(vconn *v, bool paused);
stutlog stuttered(vconn *v);
bool vdead(uint16_t code);
[[nodiscard]] const char *vwhy(uint16_t code);
