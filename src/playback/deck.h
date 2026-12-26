// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "plr.h"
struct Service;
typedef struct Deck Deck;
typedef enum eventkind { trackon, trackend, trackbad, trackjam, plrupdate, seekev, vevent, levelev } eventkind;
typedef enum endreason { enddone, endswap, endstop, endfailed } endreason;
typedef struct deckevent {
 struct deckevent *next;
 plr *who;
 eventkind kind;
 endreason reason;
 bool playing;
 mstatus code;
 int64_t posms, sentat, ms;
 vstatus status;
 const char *why;
 metersnap levels;
} deckevent;
[[nodiscard]] Deck *decknew(struct Service *service, strview user, plr *first);
void decksync(Deck *d, plr *next);
void deckstop(Deck *d, bool announce);
bool deckdone(const Deck *d);
void deckfree(Deck *d);
[[nodiscard]] deckevent *deckevs(Deck *d);
void deckstuck(Deck *d, int64_t now);
void decklyric(Deck *d, int64_t posms);
bool deckpos(Deck *d, uint64_t gen, int64_t *posms);
bool deckhang(const Deck *d);
bool deckmin(const Deck *d, uint64_t *sent, uint64_t *lost);
