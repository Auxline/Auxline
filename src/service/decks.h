// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "service.h"
#include "../playback/deck.h"
deckstatus deck_apply_snap(Service *service, strview session_id, plr *snapshot, uint64_t now_ms, bool pos_explicit, bool *snapshot_taken);
deckstatus check_update(Service *service, strview session_id, strview guild_id, const plrpatch *patch, uint64_t now_ms);
void core_request_stop(Service *service, strview session_id, strview guild_id);
void stop_session(Service *service, strview session_id);
struct ServiceDeck *deck_find(Service *service, strview session_id, strview guild_id);
void deck_tick(Service *service, uint64_t now_ms);
bool destroy_decks(Service *service);
void core_frame_stats(const Service *service, statssnap *snapshot);
void deck_counts(const Service *service, size_t *active, size_t *retiring);
