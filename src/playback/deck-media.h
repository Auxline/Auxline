// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck-state.h"
void deck_cancel_locked(Deck *deck);
cancel_token *deck_new_cancel(Deck *deck);
void deck_drop_cancel(Deck *deck, cancel_token **token_pointer);
void release_identity(Deck *deck);
bool deck_renew_cancel(Deck *deck, cancel_token **token_pointer);
void deck_drop_pipe(Deck *deck);
void deck_close_audio(Deck *deck);
int64_t resume_pos(const Deck *deck);
bool deck_load_track(Deck *deck);
