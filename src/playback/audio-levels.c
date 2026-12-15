// SPDX-License-Identifier: Apache-2.0
#include "audio-levels.h"
#include "deck-state.h"
#include "../audio.h"
static void publish_levels(Deck *deck) {
 mtx_lock(&deck->event_mutex);
 const bool was_available = atomic_load_explicit(&deck->levels_ready, memory_order_relaxed);
 deck->audio_levels.track_gen = deck->active_track_gen;
 deck->audio_levels.voice_gen = atomic_load_explicit(&deck->active_voice_gen, memory_order_acquire);
 deck->audio_levels.levels_gen = deck->active_levels_gen;
 deck->audio_levels.snapshot = deck->meter_result;
 deck->audio_levels.win_start = deck->meter_start;
 deck->audio_levels.win_end = deck->meter_end;
 deck->audio_levels.position_ms = deck->last_sent_ms;
 atomic_store_explicit(&deck->levels_ready, true, memory_order_release);
 mtx_unlock(&deck->event_mutex);
 if(!was_available) deck_schedule_ready(deck);
}
void deck_stage_levels(Deck *deck, const metersnap *snapshot) {
 if(deck->meter_ready) return;
 const uint64_t win_end = deck_add_samples(deck->levels_queued, framesamples);
 if(win_end <= deck->levels_start || win_end - deck->levels_start != meterring) return;
 deck->meter_result = *snapshot;
 deck->meter_start = deck->levels_start;
 deck->meter_end = win_end;
 deck->meter_ready = true;
}
void advance_levels(Deck *deck, bool publish_snapshot) {
 if(deck->stale_frames) {
  --deck->stale_frames;
  return;
 }
 deck->levels_sent = deck_add_samples(deck->levels_sent, framesamples);
 if(!publish_snapshot || !deck->meter_ready || deck->levels_sent < deck->meter_end) return;
 publish_levels(deck);
 deck->meter_ready = false;
 deck->levels_start = deck->levels_sent;
}
void levels_reset(Deck *deck) {
 uint64_t win_start = deck->levels_queued;
 if(deck->has_pending_frame || (!deck->stale_frames && deck->transport && voice_has_audio(deck->transport) && win_start == deck->levels_sent))
  win_start = deck_add_samples(win_start, framesamples);
 if(win_start < deck->levels_sent) win_start = deck->levels_sent;
 deck->levels_start = win_start;
}
void levels_new_track(Deck *deck) {
 deck->stale_frames = deck->frame_pos_count;
 deck->levels_sent = 0;
 deck->levels_queued = 0;
 deck->levels_start = 0;
 deck->meter_ready = false;
}
void deck_drop_levels(Deck *deck) {
 deck->meter_ready = false;
 mtx_lock(&deck->event_mutex);
 atomic_store_explicit(&deck->levels_ready, false, memory_order_release);
 mtx_unlock(&deck->event_mutex);
}
