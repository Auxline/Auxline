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
