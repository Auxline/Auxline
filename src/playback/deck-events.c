// SPDX-License-Identifier: Apache-2.0
#include "deck-events.h"
#include "clock.h"
#include "deck-frames.h"
#include <time.h>
static bool deck_event_stale(const void *context, const deckevent *event) {
 const Deck *deck = context;
 if(event->kind == trackend || event->kind == track_error || event->kind == track_replaced) return false;
 const uint64_t voice_gen = atomic_load_explicit(&deck->active_voice_gen, memory_order_acquire);
 return event->track_gen != deck->active_track_gen || event->voice_gen != voice_gen;
}
void deck_prune_events(Deck *deck) {
 mtx_lock(&deck->event_mutex);
 if(queue_prune(&deck->event_queue, deck_event_stale, deck)) cnd_signal(&deck->event_space_condition);
 mtx_unlock(&deck->event_mutex);
}
void deck_notify(Deck *deck) { wake_notify(deck->wake_signal); }
void deck_schedule_ready(Deck *deck) {
 if(!deck->ready_notice) return;
 atomic_store_explicit(&deck->ready_pending, true, memory_order_release);
 deck_notify(deck);
}
void deck_deliver_ready(Deck *deck) {
 if(!deck->ready_notice || !atomic_load_explicit(&deck->ready_pending, memory_order_acquire) || !atomic_exchange_explicit(&deck->ready_pending, false, memory_order_acq_rel))
  return;
 deck->ready_notice(deck->event_context);
}
static void push_terminal(Deck *deck, const deckevent *events, size_t count) {
 mtx_lock(&deck->event_mutex);
 const eventkind kind = events[count - 1U].kind;
 const uint64_t group_gen = events[count - 1U].track_gen;
 bool use_reservation = false;
 bool notice_sent = false;
 bool deadline_ready = false;
 bool deadline_passed = false;
 struct timespec stop_deadline = {};
 for(;;) {
  use_reservation = false;
  if((kind == trackend || kind == track_replaced) && deck->event_queue.terminal_gen) {
   if(deck->event_queue.terminal_gen == group_gen) {
    use_reservation = true;
   } else if(kind == trackend) {
    queue_note_overflow(&deck->event_queue, &events[0]);
    deck->event_queue.terminal_gen = 0;
   }
  }
  if(deck->event_queue.event_count + count + (deck->event_queue.terminal_gen && !use_reservation) <= event_cap) break;
  if(!notice_sent) {
   mtx_unlock(&deck->event_mutex);
   deck_schedule_ready(deck);
   deck_deliver_ready(deck);
   mtx_lock(&deck->event_mutex);
   notice_sent = true;
   continue;
  }
  if(atomic_load_explicit(&deck->stop_requested, memory_order_acquire)) {
   if(deadline_passed) goto overflow;
   if(!deadline_ready) {
    timespec_get(&stop_deadline, TIME_UTC);
    timespec_add_ms(&stop_deadline, 250);
    deadline_ready = true;
   }
   const int wait_status = cnd_timedwait(&deck->event_space_condition, &deck->event_mutex, &stop_deadline);
   if(wait_status == thrd_success) continue;
   if(wait_status == thrd_timedout) {
    deadline_passed = true;
    continue;
   }
   goto overflow;
  }
  cnd_wait(&deck->event_space_condition, &deck->event_mutex);
 }
 if(use_reservation) deck->event_queue.terminal_gen = 0;
 for(size_t index = 0; index < count; ++index) queue_append(&deck->event_queue, &events[index]);
 if(kind == trackend && deck->active_track_gen == group_gen) deck->event_revision = 0;
 goto done;
overflow:
 queue_note_overflow(&deck->event_queue, &events[0]);
 if(use_reservation) deck->event_queue.terminal_gen = 0;
done:
 mtx_unlock(&deck->event_mutex);
 deck_schedule_ready(deck);
}
void deck_emit_replaced(Deck *deck, uint64_t generation) {
 const deckevent event = {.kind = track_replaced, .track_gen = generation};
 push_terminal(deck, &event, 1);
}
void release_terminal(Deck *deck) {
 mtx_lock(&deck->event_mutex);
 const bool matches = deck->event_queue.terminal_gen != 0;
 if(matches) {
  deck->event_queue.terminal_gen = 0;
  cnd_signal(&deck->event_space_condition);
 }
 mtx_unlock(&deck->event_mutex);
 if(matches) deck_schedule_ready(deck);
}
void deck_flush_error(Deck *deck) {
 if(!deck->terminal_pending) return;
 const deckevent event = deck->terminal_error;
 deck->terminal_pending = false;
 push_terminal(deck, &event, 1);
}
bool deck_event_push(Deck *deck, const deckevent *event) {
 mtx_lock(&deck->event_mutex);
 const queue_push result = event_queue_put(&deck->event_queue, event, deck_event_stale, deck);
 mtx_unlock(&deck->event_mutex);
 if(result == queue_first) {
  if(event->kind != player_update) deck_schedule_ready(deck);
  else if(deck->ready_notice) atomic_store_explicit(&deck->ready_pending, true, memory_order_release);
 }
 return result != queue_full;
}
bool deck_take_event(Deck *deck, deckevent *event) {
 mtx_lock(&deck->event_mutex);
 const bool queued = queue_take(&deck->event_queue, event);
 const bool available = queued || queue_take_overflow(&deck->event_queue, event);
 if(queued) cnd_signal(&deck->event_space_condition);
 mtx_unlock(&deck->event_mutex);
 if(queued && event->kind != player_update) deck_notify(deck);
 return available;
}
void deck_lyrics_next(Deck *deck, uint64_t position_ms) {
 if(deck) atomic_store_explicit(&deck->lyrics_next_ms, position_ms, memory_order_release);
}
bool deck_lyrics_pos(Deck *deck, uint64_t generation, int64_t *position_ms) {
 mtx_lock(&deck->event_mutex);
 const bool current = !deck->events_resetting && deck->event_revision && deck->active_track_gen == generation;
 if(current) *position_ms = (int64_t)atomic_load_explicit(&deck->watchdog.position_ms, memory_order_acquire);
 mtx_unlock(&deck->event_mutex);
 return current;
}
void deck_lyrics_step(Deck *deck) {
 uint_fast64_t next = atomic_load_explicit(&deck->lyrics_next_ms, memory_order_acquire);
 if((uint64_t)deck->last_sent_ms >= next && atomic_compare_exchange_strong_explicit(&deck->lyrics_next_ms, &next, UINT64_MAX, memory_order_acq_rel, memory_order_relaxed))
  deck_schedule_ready(deck);
}
bool deck_take_levels(Deck *deck, decklevels *audio_levels) {
 if(!atomic_load_explicit(&deck->levels_ready, memory_order_acquire)) return false;
 mtx_lock(&deck->event_mutex);
 if(!atomic_load_explicit(&deck->levels_ready, memory_order_relaxed)) {
  mtx_unlock(&deck->event_mutex);
  return false;
 }
 *audio_levels = deck->audio_levels;
 atomic_store_explicit(&deck->levels_ready, false, memory_order_release);
 mtx_unlock(&deck->event_mutex);
 deck_notify(deck);
 return true;
}
static errorseverity deck_severity(media_error_code code) {
 switch(code) {
 case bad_media_err:
 case error_no_source: return error_suspicious;
 case error_decode:
 case error_encode:
 case error_internal: return error_fault;
 default: return error_common;
 }
}
static deckevent event_at(const Deck *deck, eventkind kind, int64_t position_ms) {
 return (deckevent){
 .kind = kind,
 .track_gen = deck->active_track_gen,
 .voice_gen = atomic_load_explicit(&deck->active_voice_gen, memory_order_acquire),
 .position_ms = position_ms,
 };
}
static void save_error(Deck *deck, deckevent *event, strview detail) {
 const size_t limit = sizeof(event->error_detail) - 1U;
 text_copyz(event->error_detail, (strview){detail.data, detail.size < limit ? detail.size : limit});
 if(deck->terminal_pending) deck_flush_error(deck);
 deck->terminal_error = *event;
 deck->terminal_pending = true;
}
void deck_emit_error(Deck *deck, const media_error_view *error, const char *fallback_detail) {
 deckevent event = event_at(deck, track_error, deck->cur_pos_ms);
 strview detail;
 if(error && error->detail.data) {
  event.fault_severity = deck_severity(error->code);
  event.error_domain = deck_error_pipe;
  event.error_code = (uint32_t)error->code;
  detail = error->detail;
 } else {
  detail = text_from(fallback_detail);
 }
 save_error(deck, &event, detail);
}
void emit_link_error(Deck *deck, const voice_error *error, const char *fallback_detail) {
 deckevent event = event_at(deck, track_error, deck->cur_pos_ms);
 event.fault_severity = error != nullptr && error->kind == error_bad_creds ? error_suspicious : error_common;
 event.error_domain = deck_error_voice;
 event.error_code = !error ? 0 : (uint32_t)error->kind;
 save_error(deck, &event, text_from(fallback_detail));
}
void deck_emit_end(Deck *deck, endreason reason, const plr *snapshot) {
 if(!snapshot || !snapshot->track || deck->track_completed) {
  deck_flush_error(deck);
  return;
 }
 deck_stutter_flush(deck);
 dog_start_track(deck, false);
 deck->track_completed = true;
 deckevent event = {
 .kind = trackend,
 .end_reason = reason,
 .track_gen = snapshot->track_gen,
 .voice_gen = snapshot->voice_gen,
 .position_ms = deck->cur_pos_ms,
 };
 if(deck->terminal_pending && deck->terminal_error.track_gen == event.track_gen) {
  const deckevent group[] = {deck->terminal_error, event};
  deck->terminal_pending = false;
  push_terminal(deck, group, 2);
 } else {
  deck_flush_error(deck);
  push_terminal(deck, &event, 1);
 }
}
void deck_emit_start(Deck *deck, int64_t sent_at_ms, uint64_t start_ms) {
 if(!deck->current_snapshot || !deck->current_snapshot->track || deck->track_completed) return;
 deckevent event = event_at(deck, track_start, deck->last_sent_ms);
 event.start_ms = start_ms;
 event.sent_at_ms = sent_at_ms;
 if(deck_event_push(deck, &event)) dog_start_track(deck, true);
}
bool deck_emit_update(Deck *deck, bool playing, int64_t sent_at_ms) {
 deckevent event = event_at(deck, player_update, deck->last_sent_ms);
 event.sent_at_ms = sent_at_ms;
 event.playing = playing;
 if(deck->current_snapshot) event.voice_status = deck->last_voice_status;
 return deck_event_push(deck, &event);
}
void deck_emit_seek(Deck *deck, int64_t position_ms, bool accepted) {
 deckevent event = event_at(deck, seek_event, position_ms);
 event.seek_accepted = accepted;
 deck_event_push(deck, &event);
}
bool deck_emit_voice(Deck *deck, voicestatus status) {
 deckevent event = event_at(deck, voice_event, deck->last_sent_ms);
 event.voice_status = status;
 event.voice_ms = deck_now_ms();
 return deck_event_push(deck, &event);
}
