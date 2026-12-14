// SPDX-License-Identifier: Apache-2.0
#include "watchdog.h"
#include <string.h>
void watchdog_publish_locked(deckwatch *watchdog, bool active, uint64_t track_gen, uint64_t voice_gen, const trackrange *active_range, const trackrange *snapshot_range,
                             uint64_t now_ms) {
 const bool was_active = atomic_load_explicit(&watchdog->active, memory_order_relaxed);
 const bool track_gen_changed = watchdog->track_gen != track_gen;
 const bool voice_gen_changed = watchdog->voice_gen != voice_gen;
 const bool was_suspended = watchdog->suspended;
 const uint64_t frame_pos_ms = atomic_load_explicit(&watchdog->frame_pos_ms, memory_order_acquire);
 if(track_gen_changed) watchdog->event_emitted = false;
 if(track_gen_changed || voice_gen_changed || was_active != active) {
  watchdog->last_frame_pos_ms = was_suspended ? now_ms : frame_pos_ms;
  watchdog->pending_active = false;
  watchdog->pending_since_ms = 0;
 } else if(was_suspended) {
  const uint64_t suspended_ms = now_ms - watchdog->suspend_ms;
  if(frame_pos_ms > watchdog->last_frame_pos_ms) {
   watchdog->last_frame_pos_ms = frame_pos_ms < watchdog->suspend_ms ? frame_pos_ms + suspended_ms : now_ms;
   watchdog->pending_active = false;
   watchdog->pending_since_ms = 0;
  } else if(watchdog->last_frame_pos_ms) {
   const uint64_t pending_ms = watchdog->suspend_since_ms;
   watchdog->last_frame_pos_ms += pending_ms != 0 && !watchdog->pending_active ? now_ms - pending_ms : suspended_ms;
   if(watchdog->pending_active) watchdog->pending_since_ms = watchdog->pending_since_ms != 0 ? watchdog->pending_since_ms + suspended_ms : now_ms;
  }
 }
 if(!active || !was_active || voice_gen_changed) {
  watchdog->voice_ready = false;
  watchdog->link_gen = 0;
 }
 if(!active || track_gen_changed || voice_gen_changed) {
  watchdog->pending_active = false;
  watchdog->pending_since_ms = 0;
 }
 watchdog->track_gen = track_gen;
 watchdog->voice_gen = voice_gen;
 if(active_range->present) watchdog->source_range = *active_range;
 else if(snapshot_range) watchdog->source_range = *snapshot_range;
 else watchdog->source_range = (typeof(watchdog->source_range)){};
 atomic_store_explicit(&watchdog->active, active, memory_order_release);
 watchdog->suspended = false;
 watchdog->suspend_ms = 0;
 watchdog->suspend_since_ms = 0;
}
void watchdog_suspend_locked(deckwatch *watchdog, uint64_t now_ms) {
 if(watchdog->suspended) return;
 watchdog->suspend_ms = now_ms;
 watchdog->suspend_since_ms = watchdog->pending_active ? watchdog->pending_since_ms : 0;
 watchdog->suspended = true;
}
void dog_reset_locked(deckwatch *watchdog) {
 watchdog->voice_ready = false;
 watchdog->link_gen = 0;
 watchdog->pending_active = false;
 watchdog->pending_since_ms = 0;
}
bool watchdog_check_locked(deckwatch *watchdog, uint64_t now_ms, uint64_t active_voice_gen, uint64_t voice_gen, bool status_valid, const voice_status_snapshot *status,
                           const queuestate *buffer, deckevent *stuck) {
 if(!active_voice_gen || active_voice_gen != voice_gen || !status_valid || !status->generation) {
  dog_reset_locked(watchdog);
  return false;
 }
 if(!status->connected || !status->ready || status->awaiting_dave || status->reconnecting || !buffer->ready) {
  watchdog->voice_ready = false;
  watchdog->link_gen = status->generation;
  watchdog->pending_active = false;
  watchdog->pending_since_ms = 0;
  return false;
 }
 if(!watchdog->voice_ready || watchdog->link_gen != status->generation) {
  watchdog->voice_ready = true;
  watchdog->link_gen = status->generation;
  watchdog->last_frame_pos_ms = now_ms;
  watchdog->pending_active = false;
  watchdog->pending_since_ms = 0;
  return false;
 }
 const uint64_t frame_pos_ms = atomic_load_explicit(&watchdog->frame_pos_ms, memory_order_acquire);
 if(frame_pos_ms > watchdog->last_frame_pos_ms) {
  watchdog->last_frame_pos_ms = frame_pos_ms;
  watchdog->pending_active = false;
  watchdog->pending_since_ms = 0;
 }
 const bool pending_frame = atomic_load_explicit(&watchdog->pending_frame, memory_order_acquire);
 const bool backpressured = pending_frame || buffer->buffered >= 6;
 if(backpressured) {
  if(!watchdog->pending_active) {
   watchdog->pending_active = true;
   watchdog->pending_since_ms = now_ms;
  }
  return false;
 }
 if(watchdog->pending_active) {
  if(now_ms >= watchdog->pending_since_ms) {
   const uint64_t paused_ms = now_ms - watchdog->pending_since_ms;
   if(watchdog->last_frame_pos_ms <= UINT64_MAX - paused_ms) watchdog->last_frame_pos_ms += paused_ms;
   else watchdog->last_frame_pos_ms = now_ms;
  }
  watchdog->pending_active = false;
  watchdog->pending_since_ms = 0;
 }
 if(watchdog->event_emitted || !watchdog->last_frame_pos_ms || now_ms < watchdog->last_frame_pos_ms || now_ms - watchdog->last_frame_pos_ms < 10000) return false;
 *stuck = (deckevent){
 .kind = track_stuck,
 .track_gen = watchdog->track_gen,
 .voice_gen = watchdog->voice_gen,
 .link_gen = status->generation,
 .position_ms = (int64_t)atomic_load_explicit(&watchdog->position_ms, memory_order_acquire),
 .source_range = watchdog->source_range,
 };
 return true;
}
