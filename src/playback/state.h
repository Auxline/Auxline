// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../service/service.h"
#include "clock.h"
#include "voice.h"
struct Deck {
 wake signal;
 Deck *next;
 bool busy, lazy, hot;
 mtx_t lock;
 _Atomic(plr *) pending;
 deckevent *events, **tail;
 uint64_t rev;
 bool announce;
 atomic_bool stopping, finished;
 stopflag cancel;
 atomic_int_fast64_t sentms, lrcms, waiting;
 atomic_uint_fast64_t minute;
 Service *service;
 vconn *voice;
 char user[21];
 playid *pick;
 mediapipe *pipe;
 plr *now, *later;
 vstatus status;
 uint32_t vrev;
 bool eof, done, started, steady;
 int64_t pos, tailms, startms, meterms, reportms, lostms, waited, minuteat;
 uint64_t minsent, minlost;
 metersnap *meter;
};
static inline bool deckquit(const Deck *d) { return atomic_load_explicit(&d->stopping, memory_order_acquire); }
void deckapply(Deck *d, plr *next);
bool deckstep(Deck *d);
void deckclose(Deck *d);
void deckemit(Deck *d, const deckevent *e);
