// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "decks.h"
#include "service-state.h"
typedef struct track_hist {
 track_end snapshot;
 uint64_t play_ms, seek_ms;
 size_t source;
 bool error_emitted;
} track_hist;
struct pending_update {
 plr *player;
 bool new_history;
 bool history_ready;
 bool explicit_pos;
};
struct ServiceDeck {
 char session_id[session_id_cap];
 char guild_id[guild_cap];
 size_t guild_id_size;
 uint64_t session_hash;
 Deck *deck;
 struct pending_update pending;
 uint64_t levels_track;
 uint64_t levels_voice;
 uint64_t levels_version;
 uint64_t levels_end;
 track_hist *track_history;
 size_t history_count;
 size_t history_cap;
 int64_t sent_at_ms;
 uint64_t played_rev, measured_seek, voice_lost_ms;
 bool stop_requested;
 bool advance_pending;
 bool deliver_stops;
 bool terminal_overflow_hit;
 bool deliver_overrun;
 bool voice_ready;
 bool voice_lost;
};
track_hist *history_find(struct ServiceDeck *entry, uint64_t generation);
void history_remove(struct ServiceDeck *entry, uint64_t generation);
void deck_drop_pending(struct ServiceDeck *entry);
strview end_reason_of(endreason reason);
void deck_send_reply(Service *service, strview session_id, jsonreply *response);
void deck_drain(Service *service, struct ServiceDeck *entry, uint64_t now_ms, bool deliver_events);
