// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck-state.h"
void deck_fail_pipe(Deck *deck);
bool reset_levels(Deck *deck);
bool deck_in_range(const Deck *deck, int64_t position_ms);
bool deck_apply_end(Deck *deck, const plr *snapshot);
bool deck_apply_seek(Deck *deck, int64_t position_ms);
bool deck_stage_seek(Deck *deck, int64_t position_ms);
bool deck_commit_seek(Deck *deck);
bool deck_rewind_pipe(Deck *deck, int64_t position_ms);
bool deck_recover(Deck *deck);
