// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "service.h"
#include "../session/id.h"
#include <stdatomic.h>
static constexpr size_t session_id_cap = session_id_len + 1U;
struct Service {
 const config *config;
 Registry *registry;
 StatsCollector *stats;
 send_fn send;
 wake_fn wake;
 void *transport_context;
 media_catalog *catalog;
 atomic_bool events_pending;
 struct ServiceDeck *decks;
 size_t deck_count;
 size_t deck_capacity;
 struct ServiceClient *clients;
 size_t connected_count;
 size_t session_count;
 size_t session_capacity;
 media_resolver *resolver;
 struct LyricsRuntime *lyrics;
 struct livelyrics *live_lyrics;
 uint64_t next_dog_ms;
 uint64_t next_stats_ms;
 uint64_t next_log_ms;
 bool stats_active;
};
typedef struct player_result {
 int status;
 const char *message;
} player_result;
player_result service_update_player(Service *service, strview session_id, strview guild_id, const plr *current, const plrpatch *patch, uint64_t now_ms, jsonreply *body);
bool service_delete_player(Service *service, strview session_id, strview guild_id, uint64_t now_ms);
void deliver_event(Service *service, strview session_id, char **data, size_t size);
void clients_free(Service *service);
bool stats_reply(Service *service, route_reply *response, bool v1, bool event);
