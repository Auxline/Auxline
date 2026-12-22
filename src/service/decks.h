// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "service.h"
#include "../playback/deck.h"
struct svcdeck;
deckstatus deck_apply_snap(Service *service, struct svcdeck *entry, strview session_id, plr *snapshot, uint64_t now_ms, const plrpatch *patch);
deckstatus check_update(Service *service, struct svcdeck *entry, const plrpatch *patch, const plr *current);
void core_request_stop(Service *service, strview session_id, strview guild_id);
void stop_session(Service *service, strview session_id);
struct svcdeck *deck_find(Service *service, strview session_id, strview guild_id);
void deck_tick(Service *service, uint64_t now_ms);
bool destroy_decks(Service *service);
void core_frame_stats(const Service *service, statssnap *snapshot);
void deck_counts(const Service *service, size_t *active, size_t *retiring);
