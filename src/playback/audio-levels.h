// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck.h"
void deck_stage_levels(Deck *deck, const metersnap *snapshot);
void advance_levels(Deck *deck);
void levels_reset(Deck *deck);
void levels_new_track(Deck *deck);
void deck_drop_levels(Deck *deck);
void levels_restart(Deck *deck);
