// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "plr.h"
struct Service;
typedef struct Deck Deck;
typedef enum eventkind { trackstart, trackend, trackerror, trackstuck, updateplayer, seekev, voiceevent, levelev } eventkind;
typedef enum endreason { endfinished, endreplaced, endstopped, endfailed } endreason;
typedef struct deckevent {
 struct deckevent *next;
 plr *who;
 eventkind kind;
 endreason reason;
 bool playing, fromvoice;
 mediastatus code;
 int64_t position_ms, sentat, ms;
 voicestatus status;
 const char *why;
 metersnap levels;
} deckevent;
[[nodiscard]] Deck *deckcreate(struct Service *service, strview user, plr *first);
void deckupdate(Deck *d, plr *next);
void deckstop(Deck *d, bool announce);
bool deckdone(const Deck *d);
void deckfree(Deck *d);
[[nodiscard]] deckevent *deckevents(Deck *d);
void deckstuck(Deck *d, int64_t now);
void decklyric(Deck *d, int64_t position_ms);
bool deckpos(Deck *d, uint64_t gen, int64_t *position_ms);
bool deckhangup(const Deck *d);
bool deckminute(const Deck *d, uint64_t *sent, uint64_t *lost);
