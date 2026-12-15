// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck-state.h"
bool deck_drop_link(Deck *deck, uint64_t voice_gen);
void deck_link_error(Deck *deck, const char *detail);
void deck_new_link(Deck *deck, const plr *snapshot);
bool deck_update_voice(Deck *deck);
