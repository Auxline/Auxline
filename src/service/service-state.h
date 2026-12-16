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
 void *send_context;
 wake_fn wake;
 void *wake_context;
 media_catalog *catalog;
 char (*id_sessions)[session_id_cap];
 size_t id_session_count;
 atomic_bool events_pending;
 struct ServiceDeck *decks;
 size_t deck_count;
 size_t deck_capacity;
 struct ServiceClient *clients;
 size_t client_count;
 size_t client_capacity;
 struct HeldEvent *held_events;
 size_t held_count;
 media_resolver *resolver;
 struct LyricsRuntime *lyrics;
 struct livelyrics *live_lyrics;
 uint64_t next_dog_ms;
 uint64_t next_stats_ms;
 uint64_t next_log_ms;
 bool stats_active;
};
void deliver_event(Service *service, strview session_id, char **data, size_t size);
void clients_free(Service *service);
bool stats_reply(Service *service, route_reply *response, bool v1, bool event);
