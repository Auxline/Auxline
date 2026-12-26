// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "crypto.h"
#include "net/net.h"
typedef struct wake {
 au64 state;
 void (*ready)(struct wake *w, bool now);
} wake;
static inline u64 wakegen(const wake *w) { return aload(&w->state, acq) >> 1; }
static inline bool wakearm(wake *w, u64 gen) { return atomic_fetch_or_explicit(&w->state, 1, acqrel) >> 1 == gen; }
static inline void wakeoff(wake *w) { atomic_fetch_and_explicit(&w->state, ~1UL, relaxed); }
static inline void wakeup(wake *w, bool now) {
 if(aadd(&w->state, 2, rel) & 1 || now) w->ready(w, now);
}
typedef struct vconn vconn;
typedef struct vstate {
 auint refs;
 strview token, session, endpoint, channel;
} vstate;
typedef struct vstatus {
 bool ready, waitdave;
 u16 closecode;
 i64 pingms;
 const char *fault;
} vstatus;
typedef struct stutlog {
 i64 posms, endms, maxms;
 u64 count;
} stutlog;
typedef struct vstat {
 vstatus status;
 u64 sent, lost;
 i64 endms;
 uz queued, room;
 u32 rev;
 stutlog stutter;
} vstat;
typedef struct pkttotals { u64 sent, lost; } pkttotals;
pkttotals vtotals(void);
[[nodiscard]] vconn *vopen(wake *w);
void vdial(vconn *v, strview user, const char *guild, const vstate *to);
void vhangup(vconn *v);
bool vclosed(vconn *v);
void vfree(vconn *v);
vstat vstats(vconn *v);
void vpush(vconn *v, strview opus, i64 endms);
void vclear(vconn *v);
int vtail(vconn *v);
void vpause(vconn *v, bool paused);
stutlog stuttered(vconn *v);
bool vdead(u16 code);
[[nodiscard]] const char *vwhy(u16 code);
typedef struct davectx davectx;
void davesend(vconn *v, u8 op, const u8 *data, uz n);
void davereply(vconn *v, int op, int id);
[[nodiscard]] davectx *davenew(u64 user, u64 channel, vconn *v);
void davefree(davectx *c);
bool daveready(const davectx *c);
void davesess(davectx *c, u16 version);
void daveprep(davectx *c, int id, u16 version);
void daverun(davectx *c, int id);
void daveread(davectx *c, u8 op, const u8 *data, uz n);
uz daveseal(davectx *c, const u8 *opus, uz n, u8 *out);
enum { slots= 8 };
typedef struct vframe {
 struct vframe *next;
 i64 endms;
 uz size, cap;
 char data[];
} vframe;
typedef struct vseat {
 i64 due;
 vconn *v;
} vseat;
typedef struct vbatch {
 struct mmsghdr all[64];
 struct iovec parts[64];
 vconn *who[64];
 u8 data[64][12 + opusmost + 64];
} vbatch;
typedef struct vline {
 mutex lock;
 vconn *poked;
 uz count;
 vseat *live;
 uz seats;
 unsigned held;
 vbatch *batch;
 int poller, bell, alarm, udp;
} vline;
struct vconn {
 vconn *next;
 vline *line;
 uz seat;
 i64 timer;
 bool woken, stop, live, io, renew, dead, ready, awaiting, probing, keyed, speaking, paused;
 mutex lock;
 cond gone;
 wake *wake;
 const char *fault, *why;
 webdial *dial;
 wslink *ws;
 davectx *dave;
 aead aead;
 i64 nexttry, giveup, nextbeat, nextprobe, nextping, beatns, pingms;
 int udp, seq;
 struct sock4 to;
 unsigned beats, attempts;
 u32 rev, nonce, ssrc, timestamp, pings;
 u16 sequence, closecode;
 i64 nextframe, slot, lastpkt, rtpclock;
 int silence, streak;
 vframe *first, **last, *spare;
 uz count;
 u64 sent, lost;
 i64 endms;
 i64 mediaat, mediams, gapat;
 stutlog gaps, stutter;
 u64 user, channel;
 vframe *stock;
 char *identify, url[96];
};
static inline void warm(const void *at, uz n) {
 for(uz i= 0; i < n; i+= 64) __builtin_prefetch((const char *)at + i, 1);
}
void vpoke(vconn *v);
void vflush(vline *l);
void vwatch(int fd, u32 events, vconn *v);
void gwstep(vconn *v, i64 now);
void gwclose(vconn *v);
void gwspeak(vconn *v, bool on);
void stutzero(vconn *v);
uz vcut(vframe **at);
int vplay(vconn *v, i64 now);
i64 vdue(const vconn *v);
