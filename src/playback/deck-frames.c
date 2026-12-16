// SPDX-License-Identifier: Apache-2.0
#include "clock.h"
#include "deck-frames.h"
#include "deck-timeline.h"
#include "audio-levels.h"
#include "deck-events.h"
#include "deck-media.h"
#include "log/log.h"
#include <inttypes.h>
#include <stdio.h>
static void log_stutter(const Deck *deck, stutterlog report) {
 if(!report.count) return;
 const int64_t pos = report.position_ms / 1000;
 if(report.count == 1)
  log_line(log_warn, "player", "stutter · %.*s · %" PRId64 ":%02" PRId64 " · %s", (int)deck->guild_id_size, deck->guild_id, pos / 60, pos % 60, log_ms(report.max_ms).text);
 else {
  const int64_t end = report.end_ms / 1000;
  char range[24] = "";
  if(end != pos) snprintf(range, sizeof(range), "...%" PRId64 ":%02" PRId64, end / 60, end % 60);
  log_line(log_warn, "player", "stutter %" PRIu64 "x · %.*s · %" PRId64 ":%02" PRId64 "%s · max %s", report.count, (int)deck->guild_id_size, deck->guild_id, pos / 60, pos % 60,
           range, log_ms(report.max_ms).text);
 }
}
void deck_stutter_flush(Deck *deck) { log_stutter(deck, voice_stutter_flush(deck->transport)); }
static void reset_frames(Deck *deck) {
 size_t queued_frames = 0;
 if(deck->transport) {
  const framestats outcomes = voice_frame_counts(deck->transport, &queued_frames, nullptr);
  if(deck->has_outcome && outcomes.local_sent >= deck->last_frames.local_sent && outcomes.clocked_no_key >= deck->last_frames.clocked_no_key) {
   const uint64_t local_delta = outcomes.local_sent - deck->last_frames.local_sent + (outcomes.clocked_no_key - deck->last_frames.clocked_no_key);
   const size_t consumed = local_delta > deck->frame_pos_count ? deck->frame_pos_count : (size_t)local_delta;
   const size_t stale = consumed < deck->stale_frames ? consumed : deck->stale_frames;
   deck->stale_frames -= stale;
   deck->levels_sent = deck_add_samples(deck->levels_sent, (uint64_t)(consumed - stale) * framesamples);
   deck->frame_pos_head = (deck->frame_pos_head + consumed) % 8U;
   deck->frame_pos_count -= consumed;
  }
  deck->last_frames = outcomes;
  deck->has_outcome = true;
  if(queued_frames > deck->frame_pos_count) queued_frames = deck->frame_pos_count;
 } else {
  deck->has_outcome = false;
  deck->stale_frames = 0;
 }
 deck->frame_pos_count = queued_frames;
 if(!deck->frame_pos_count) deck->frame_pos_head = 0;
 if(deck->stale_frames > deck->frame_pos_count) deck->stale_frames = deck->frame_pos_count;
 const size_t counted_frames = deck->frame_pos_count - deck->stale_frames;
 const uint64_t pending_samples = (uint64_t)counted_frames * framesamples;
 deck->levels_queued = deck_add_samples(deck->levels_sent, pending_samples);
 deck->meter_ready = false;
}
void deck_reset_frames(Deck *deck) {
 reset_frames(deck);
 levels_reset(deck);
}
void reset_link_queue(Deck *deck) {
 voice_clear_queue(deck->transport);
 reset_frames(deck);
 deck->last_frame_ms = 0;
 pending_frame_set(deck, false);
 levels_reset(deck);
}
static void deck_count_frames(Deck *deck, uint64_t sent, uint64_t nulled, uint64_t now_ms) {
 const bool playing = deck->current_snapshot != nullptr && !deck->current_snapshot->paused && deck->pipeline_loaded && deck->transport && voice_link_ready(deck->transport);
 if(!deck->minute_start_ms) {
  deck->minute_start_ms = now_ms;
  deck->minute_cut = !playing;
 }
 if(!playing) deck->minute_cut = true;
 deck->frame_minute_sent += sent;
 deck->minute_nulled += nulled;
 if(now_ms - deck->minute_start_ms < 60000) return;
 const bool valid = !deck->minute_cut;
 atomic_store_explicit(&deck->stats_sent, deck->frame_minute_sent, memory_order_relaxed);
 atomic_store_explicit(&deck->stats_nulled, deck->minute_nulled, memory_order_relaxed);
 atomic_store_explicit(&deck->stats_valid, valid, memory_order_release);
 deck->minute_start_ms = now_ms;
 deck->frame_minute_sent = 0;
 deck->minute_nulled = 0;
 deck->minute_cut = !playing;
}
bool deck_frame_stats(const Deck *deck, uint64_t *sent, uint64_t *nulled) {
 if(!deck || !atomic_load_explicit(&deck->stats_valid, memory_order_acquire)) return false;
 *sent = atomic_load_explicit(&deck->stats_sent, memory_order_relaxed);
 *nulled = atomic_load_explicit(&deck->stats_nulled, memory_order_relaxed);
 return true;
}
bool deck_frame_outcome(Deck *deck, size_t *buffered) {
 VoiceTransport *transport = deck->transport;
 *buffered = SIZE_MAX;
 if(!transport) return false;
 size_t queued;
 stutterlog report;
 const framestats outcomes = voice_frame_counts(transport, &queued, &report);
 log_stutter(deck, report);
 if(!deck->has_outcome) {
  deck->last_frames = outcomes;
  deck->has_outcome = true;
  *buffered = queued;
  return false;
 }
 if(outcomes.admitted < deck->last_frames.admitted || outcomes.local_sent < deck->last_frames.local_sent || outcomes.discarded < deck->last_frames.discarded ||
    outcomes.send_failed < deck->last_frames.send_failed || outcomes.local_sent > outcomes.admitted || outcomes.clocked_no_key < deck->last_frames.clocked_no_key ||
    outcomes.clocked_no_key > outcomes.admitted - outcomes.local_sent || outcomes.discarded > outcomes.admitted - outcomes.local_sent - outcomes.clocked_no_key ||
    outcomes.send_failed > outcomes.admitted - outcomes.local_sent - outcomes.clocked_no_key - outcomes.discarded) {
  deck_reset_frames(deck);
  return deck_recover(deck);
 }
 const bool sent_media = outcomes.local_sent > deck->last_frames.local_sent;
 const uint64_t local_delta = outcomes.local_sent - deck->last_frames.local_sent + (outcomes.clocked_no_key - deck->last_frames.clocked_no_key);
 const uint64_t discarded_delta = outcomes.discarded - deck->last_frames.discarded;
 const uint64_t failed_delta = outcomes.send_failed - deck->last_frames.send_failed;
 deck->last_frames = outcomes;
 const uint64_t progress_ms = deck_now_ms();
 deck_count_frames(deck, local_delta, discarded_delta + failed_delta, progress_ms);
 if(local_delta > deck->frame_pos_count) return deck_recover(deck);
 bool track_frames_sent = false;
 for(uint64_t index = 0; index < local_delta; ++index) {
  if(!deck->stale_frames) {
   const int64_t sent_end = deck->frame_ends[deck->frame_pos_head];
   if(sent_end > deck->last_sent_ms) watchdog_set_position(deck, sent_end);
   track_frames_sent = true;
  }
  deck->frame_pos_head = (deck->frame_pos_head + 1U) % 8U;
  --deck->frame_pos_count;
  advance_levels(deck);
 }
 if(track_frames_sent) {
  deck->cur_pos_ms = deck->last_sent_ms;
  deck_lyrics_step(deck);
  if(deck->current_snapshot) deck->current_snapshot->position_ms = deck->last_sent_ms;
  const bool report_due = progress_ms >= deck->last_report_ms && progress_ms - deck->last_report_ms >= 1000;
  if(!deck->track_started || report_due) {
   const int64_t sent_at_ms = wall_ms();
   if(!deck->track_started) {
    const uint64_t first_ms = (uint64_t)outcomes.first_media_ns / 1'000'000U;
    const uint64_t start_ms = sent_media && deck->start_since && first_ms >= deck->start_since ? first_ms - deck->start_since : 0;
    deck_emit_start(deck, sent_at_ms, start_ms);
   }
   if(report_due) {
    const bool playing = deck->current_snapshot != nullptr && (!deck->current_snapshot->paused || deck->pause_pending) && deck->transport && voice_link_ready(deck->transport);
    if(deck_emit_update(deck, playing, sent_at_ms)) deck->last_report_ms = progress_ms;
   }
  }
 }
 if(discarded_delta || failed_delta) return deck_recover(deck);
 *buffered = queued;
 return track_frames_sent;
}
bool deck_send_pending(Deck *deck) {
 if(!deck->has_pending_frame || !deck->transport) return false;
 const encoded_frame encoded = {
 .opus = deck->pending_frame.data,
 .opus_length = deck->pending_frame.size,
 .position_ms = deck->pending_end_ms,
 .observe = !deck->seek_pending && !deck->current_snapshot->paused,
 };
 const voice_result result = voice_send_frame(deck->transport, encoded);
 if(result == voice_ok) {
  if(deck->frame_pos_count >= 8) {
   emit_link_error(deck, nullptr, "the voice frame outcome queue overflowed");
   deck_fail_pipe(deck);
   return true;
  }
  const size_t tail = (deck->frame_pos_head + deck->frame_pos_count) % 8U;
  deck->frame_ends[tail] = deck->pending_end_ms;
  ++deck->frame_pos_count;
  deck->levels_queued = deck_add_samples(deck->levels_queued, framesamples);
  pending_frame_set(deck, false);
  return true;
 }
 if(result == voice_congestion || result == voice_not_ready) return false;
 emit_link_error(deck, nullptr, "the voice transport rejected the encoded audio frame");
 deck_fail_pipe(deck);
 return true;
}
bool deck_finish_pipe(Deck *deck) {
 if(!deck->pipeline_eof || deck->has_pending_frame || deck->frame_pos_count) return false;
 if(voice_has_audio(deck->transport)) return false;
 deck_emit_end(deck, end_finished, deck->current_snapshot);
 deck_drop_pipe(deck);
 deck_drop_cancel(deck);
 deck->track_completed = true;
 return true;
}
