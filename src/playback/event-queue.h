// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "deck.h"
typedef struct {
 struct {
  uint64_t track_gen;
  uint64_t voice_gen;
  uint64_t link_gen;
  int64_t position_ms;
  trackrange source_range;
  uint32_t count;
 } overflow;
 bool terminal_active;
 uint64_t terminal_gen;
 deckevent events[event_cap];
 size_t event_head;
 size_t event_count;
} deck_queue;
static inline bool queue_pending(const deck_queue *queue) { return queue->event_count != 0 || queue->overflow.count || queue->terminal_active; }
static inline bool queue_fits(const deck_queue *queue, bool needs_reservation) {
 return !queue->terminal_active && !queue->overflow.count && (!needs_reservation || queue->event_count < event_cap);
}
static inline void queue_reserve(deck_queue *queue, uint64_t generation) {
 queue->terminal_active = true;
 queue->terminal_gen = generation;
}
static inline bool queue_room_end(const deck_queue *queue, size_t count, bool use_reservation) {
 const size_t reserved_slots = queue->terminal_active ? 1 : 0;
 const size_t consumed_slots = use_reservation ? 1 : 0;
 const size_t required_slots = count - consumed_slots;
 return queue->event_count + reserved_slots + required_slots <= event_cap;
}
typedef enum {
 queue_full,
 queue_added,
 queue_first,
} queue_push;
typedef bool (*event_predicate)(const void *context, const deckevent *event);
void queue_unreserve(deck_queue *queue);
void queue_note_overflow(deck_queue *queue, const deckevent *event);
void queue_append(deck_queue *queue, const deckevent *event);
bool queue_take(deck_queue *queue, deckevent *event);
bool queue_take_overflow(deck_queue *queue, deckevent *event);
bool queue_prune(deck_queue *queue, event_predicate discard, const void *context);
queue_push event_queue_put(deck_queue *queue, const deckevent *event, event_predicate stale, const void *context);
