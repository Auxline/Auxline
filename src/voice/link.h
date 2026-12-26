// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../audio.h"
#include "clock.h"
#include "dave/context.h"
#include "voice.h"
#include "webcurl.h"
#include "crypto.h"
#include <arpa/inet.h>
#include <threads.h>
static constexpr int64_t slotns= 20'000'000;
enum { slots= 8 };
typedef struct vframe {
 struct vframe *next;
 int64_t endms;
 size_t size, cap;
 char data[];
} vframe;
typedef struct vseat {
 int64_t due;
 vconn *v;
} vseat;
typedef struct vbatch {
 struct mmsghdr all[64];
 struct iovec parts[64];
 vconn *who[64];
 uint8_t data[64][12 + opusmost + 64];
} vbatch;
typedef struct vline {
 mtx_t lock;
 vconn *poked;
 size_t count;
 vseat *live;
 size_t seats;
 unsigned held;
 vbatch *batch;
 int poller, bell, alarm, udp;
} vline;
struct vconn {
 vconn *next;
 vline *line;
 size_t seat;
 int64_t timer;
 bool woken, stop, live, io, renew, dead, ready, awaiting, probing, keyed, speaking, paused;
 mtx_t lock;
 cnd_t gone;
 wake *wake;
 const char *fault, *why;
 webdial *dial;
 wslink *ws;
 davectx *dave;
 aead aead;
 int64_t nexttry, giveup, nextbeat, nextprobe, nextping, beatns, pingms;
 int udp, seq;
 struct sockaddr_in to;
 unsigned beats, attempts;
 uint32_t rev, nonce, ssrc, timestamp, pings;
 uint16_t sequence, closecode;
 int64_t nextframe, slot, lastpkt, rtpclock;
 int silence, streak;
 vframe *first, **last, *spare;
 size_t count;
 uint64_t sent, lost;
 int64_t endms;
 int64_t mediaat, mediams, gapat;
 stutlog gaps, stutter;
 uint64_t user, channel;
 vframe *stock;
 char *identify, url[288];
};
static inline void warm(const void *at, size_t n) {
 for(size_t i= 0; i < n; i+= 64) __builtin_prefetch((const char *)at + i, 1);
}
void vpoke(vconn *v);
void vflush(vline *l);
void vwatch(int fd, uint32_t events, vconn *v);
void gwstep(vconn *v, int64_t now);
void gwclose(vconn *v);
void gwspeak(vconn *v, bool on);
void stutzero(vconn *v);
size_t vcut(vframe **at);
int vplay(vconn *v, int64_t now);
int64_t vdue(const vconn *v);
