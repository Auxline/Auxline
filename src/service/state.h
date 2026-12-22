// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "service.h"
#include "session/id.h"
#include <stdatomic.h>
static constexpr size_t session_id_cap = session_id_len + 1U;
struct Service {
 const config *config;
 Registry *registry;
 procstats *stats;
 send_fn send;
 wake_fn wake;
 void *voicectx;
 media_catalog *catalog;
 atomic_bool events_pending;
 struct svcdeck *decks;
 size_t deck_count;
 size_t deck_capacity;
 struct svcclient *clients;
 size_t connected_count;
 size_t session_count;
 size_t session_capacity;
 media_resolver *resolver;
 struct lyricstate *lyrics;
 struct livelyrics *live_lyrics;
 uint64_t next_dog_ms;
 uint64_t next_stats_ms;
};
typedef struct player_result {
 int status;
 const char *message;
} player_result;
player_result svc_update(Service *service, strview session_id, strview guild_id, const plr *current, const plrpatch *patch, uint64_t now_ms, jsonreply *body);
bool svc_delete(Service *service, strview session_id, strview guild_id, uint64_t now_ms);
void deliver_event(Service *service, strview session_id, char **data, size_t size);
void clients_free(Service *service);
bool stats_reply(Service *service, route_reply *response, bool v1, bool event);
