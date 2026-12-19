// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck-state.h"
void deck_cancel_locked(Deck *deck);
bool deck_require_cancel(Deck *deck);
void deck_drop_cancel(Deck *deck);
void release_identity(Deck *deck);
bool deck_renew_cancel(Deck *deck);
void deck_drop_pipe(Deck *deck);
void deck_close_audio(Deck *deck);
int64_t resume_pos(const Deck *deck);
bool deck_load_track(Deck *deck);
