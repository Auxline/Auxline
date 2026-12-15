// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck-state.h"
plr *deck_take_snapshot(Deck *deck);
void deck_process(Deck *deck, plr *snapshot);
