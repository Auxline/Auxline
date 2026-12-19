// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck-state.h"
void deck_prune_events(Deck *deck);
void deck_notify(Deck *deck);
void deck_deliver_ready(Deck *deck);
void release_terminal(Deck *deck);
void deck_emit_replaced(Deck *deck, uint64_t generation);
void deck_flush_error(Deck *deck);
bool deck_event_push(Deck *deck, const deckevent *event);
void deck_emit_error(Deck *deck, const media_error_view *error, const char *fallback_detail);
void emit_link_error(Deck *deck, const voice_error *error, const char *fallback_detail);
void deck_emit_end(Deck *deck, endreason reason, const plr *snapshot);
void deck_emit_start(Deck *deck, int64_t sent_at_ms, uint64_t start_ms);
bool deck_emit_update(Deck *deck, bool playing, int64_t sent_at_ms);
void deck_emit_seek(Deck *deck, int64_t position_ms, bool accepted);
bool deck_emit_voice(Deck *deck, voicestatus status);
