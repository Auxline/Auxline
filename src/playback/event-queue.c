// SPDX-License-Identifier: Apache-2.0
#include "event-queue.h"
#include <inttypes.h>
#include <stdio.h>
static bool deck_event_matches(const deckevent *left, const deckevent *right) {
 if(left->kind != right->kind || left->track_gen != right->track_gen || left->voice_gen != right->voice_gen) return false;
 return left->kind == player_update || left->kind == voice_event || left->kind == track_start || left->kind == track_stuck || left->kind == seek_event;
}
static void queue_replace(deck_queue *queue, size_t index, const deckevent *event) {
 const size_t last = queue->event_count - 1U;
 if(!index && last) queue->event_head = (queue->event_head + 1U) % event_cap;
 else
  for(; index < last; ++index) queue->events[(queue->event_head + index) % event_cap] = queue->events[(queue->event_head + index + 1U) % event_cap];
 queue->events[(queue->event_head + last) % event_cap] = *event;
}
void queue_note_overflow(deck_queue *queue, const deckevent *event) {
 if(queue->overflow.count < UINT32_MAX) ++queue->overflow.count;
 queue->overflow.track_gen = event->track_gen;
 queue->overflow.voice_gen = event->voice_gen;
 queue->overflow.link_gen = event->link_gen;
 queue->overflow.position_ms = event->position_ms;
 queue->overflow.source_range = event->source_range;
}
void queue_unreserve(deck_queue *queue) {
 queue->terminal_active = false;
 queue->terminal_gen = 0;
}
void queue_append(deck_queue *queue, const deckevent *event) {
 const size_t tail = (queue->event_head + queue->event_count) % event_cap;
 queue->events[tail] = *event;
 ++queue->event_count;
}
bool queue_take(deck_queue *queue, deckevent *event) {
 if(!queue->event_count) return false;
 *event = queue->events[queue->event_head];
 queue->event_head = (queue->event_head + 1U) % event_cap;
 --queue->event_count;
 return true;
}
bool queue_take_overflow(deck_queue *queue, deckevent *event) {
 if(!queue->overflow.count) return false;
 *event = (deckevent){
 .kind = event_overflow,
 .fault_severity = error_fault,
 .error_domain = deck_error_deck,
 .error_code = terminal_overflow,
 .track_gen = queue->overflow.track_gen,
 .voice_gen = queue->overflow.voice_gen,
 .link_gen = queue->overflow.link_gen,
 .position_ms = queue->overflow.position_ms,
 .source_range = queue->overflow.source_range,
 };
 snprintf(event->error_detail, sizeof(event->error_detail), "terminal event admission invariant failed (%" PRIu32 " occurrence(s))", queue->overflow.count);
 queue->overflow = (typeof(queue->overflow)){};
 return true;
}
bool queue_prune(deck_queue *queue, event_predicate discard, const void *context) {
 size_t kept = 0;
 const size_t original_count = queue->event_count;
 for(size_t index = 0; index < original_count; ++index) {
  const size_t source = (queue->event_head + index) % event_cap;
  if(discard(context, &queue->events[source])) { continue; }
  const size_t destination = (queue->event_head + kept) % event_cap;
  if(destination != source) queue->events[destination] = queue->events[source];
  ++kept;
 }
 queue->event_count = kept;
 return kept < original_count;
}
queue_push event_queue_put(deck_queue *queue, const deckevent *event, event_predicate stale, const void *context) {
 for(size_t index = 0; index < queue->event_count; ++index) {
  const size_t slot = (queue->event_head + index) % event_cap;
  if(deck_event_matches(&queue->events[slot], event)) {
   queue_replace(queue, index, event);
   return queue_added;
  }
 }
 const size_t reserved_slots = queue->terminal_active ? 1 : 0;
 const size_t capacity = event_cap - 2U;
 if(queue->event_count + reserved_slots < capacity) {
  const bool was_empty = queue->event_count == 0;
  queue_append(queue, event);
  return was_empty ? queue_first : queue_added;
 }
 if(!stale) return queue_full;
 size_t replace_index = SIZE_MAX;
 for(size_t index = 0; index < queue->event_count; ++index) {
  const size_t slot = (queue->event_head + index) % event_cap;
  const eventkind kind = queue->events[slot].kind;
  if(kind == player_update || kind == voice_event) {
   replace_index = index;
   break;
  }
 }
 if(replace_index == SIZE_MAX) {
  for(size_t index = 0; index < queue->event_count; ++index) {
   const size_t slot = (queue->event_head + index) % event_cap;
   if(stale(context, &queue->events[slot])) {
    replace_index = index;
    break;
   }
  }
 }
 if(replace_index == SIZE_MAX) return queue_full;
 queue_replace(queue, replace_index, event);
 return queue_added;
}
