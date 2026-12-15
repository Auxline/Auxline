// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck-state.h"
void deck_reset_frames(Deck *deck);
void deck_stutter_flush(Deck *deck);
bool deck_frame_outcome(Deck *deck, VoiceTransport **measured_link, size_t *buffered);
bool deck_send_pending(Deck *deck);
bool deck_finish_pipe(Deck *deck);
