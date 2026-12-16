// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck.h"
static inline uint64_t deck_add_samples(uint64_t position, uint64_t samples) { return position > UINT64_MAX - samples ? UINT64_MAX : position + samples; }
void deck_stage_levels(Deck *deck, const metersnap *snapshot);
void advance_levels(Deck *deck);
void levels_reset(Deck *deck);
void levels_new_track(Deck *deck);
void deck_drop_levels(Deck *deck);
void levels_restart(Deck *deck);
