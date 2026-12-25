// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../audio.h"
#include "clock.h"
#include "dave/context.h"
#include "voice.h"
#include "webcurl.h"
#include "crypto.h"
#include <threads.h>
static constexpr int64_t slot_ns = 20'000'000;
enum { slots = 8 };
typedef struct voiceframe {
 struct voiceframe *next;
 int64_t end_ms;
 size_t size, cap;
 char data[];
} voiceframe;
struct voiceconn {
 voiceconn *next;
 int64_t due;
 atomic_bool woken, stop;
 bool live, io, renew, dead, ready, awaiting, probing, keyed, speaking, paused;
 mtx_t lock;
 cnd_t gone;
 wake *wake;
 const char *fault, *why;
 webdial *dial;
 wslink *ws;
 davectx *dave;
 aead aead;
 char *identify, url[288];
 uint64_t user, channel;
 int64_t nexttry, giveup, nextbeat, nextprobe, nextping, beat_ns, ping_ms;
 int udp, seq;
 unsigned beats, attempts;
 uint32_t rev, nonce, ssrc, timestamp, pings;
 uint16_t sequence, closecode;
 int64_t nextframe, slot, lastpacket, rtpclock;
 int silence, streak;
 voiceframe *first, **last, *spare;
 size_t count;
 uint64_t sent, lost;
 int64_t end_ms;
 int64_t mediaat, media_ms, gapat;
 stutterlog gaps, stutter;
};
void voicepoke(voiceconn *v);
void voicewatch(int fd, uint32_t events, voiceconn *v);
void gwstep(voiceconn *v, int64_t now);
void gwclose(voiceconn *v);
void gwspeak(voiceconn *v, bool on);
void stutterzero(voiceconn *v);
size_t voicecut(voiceframe **at);
int voiceplay(voiceconn *v, int64_t now);
int64_t voicedue(const voiceconn *v);
