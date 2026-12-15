// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck.h"
#include <stdatomic.h>
typedef struct {
 atomic_bool active;
 atomic_bool track_started;
 atomic_bool pending_frame;
 atomic_uint_fast64_t frame_pos_ms;
 atomic_uint_fast64_t position_ms;
 bool suspended;
 uint64_t suspend_ms;
 uint64_t suspend_since_ms;
 bool voice_ready;
 bool pending_active;
 bool event_emitted;
 uint64_t track_gen;
 uint64_t voice_gen;
 uint64_t link_gen;
 uint64_t last_frame_pos_ms;
 uint64_t pending_since_ms;
 trackrange source_range;
} deckwatch;
static inline void deck_watchdog_init(deckwatch *watchdog) {
 atomic_init(&watchdog->active, false);
 atomic_init(&watchdog->track_started, false);
 atomic_init(&watchdog->pending_frame, false);
 atomic_init(&watchdog->frame_pos_ms, 0);
 atomic_init(&watchdog->position_ms, 0);
}
static inline bool deck_dog_active(const deckwatch *watchdog) {
 return atomic_load_explicit(&watchdog->active, memory_order_acquire) && atomic_load_explicit(&watchdog->track_started, memory_order_acquire);
}
void watchdog_publish_locked(deckwatch *watchdog, bool active, uint64_t track_gen, uint64_t voice_gen, const trackrange *active_range, const trackrange *snapshot_range,
                             uint64_t now_ms);
void watchdog_suspend_locked(deckwatch *watchdog, uint64_t now_ms);
void dog_reset_locked(deckwatch *watchdog);
bool watchdog_check_locked(deckwatch *watchdog, uint64_t now_ms, uint64_t active_voice_gen, uint64_t voice_gen, bool status_valid, const voice_status_snapshot *status,
                           const queuestate *buffer, deckevent *stuck);
