// SPDX-License-Identifier: Apache-2.0
#include "deck-update.h"
#include "audio-levels.h"
#include "deck-events.h"
#include "deck-filters.h"
#include "deck-frames.h"
#include "deck-media.h"
#include "deck-timeline.h"
#include "deck-voice.h"
#include "track.h"
#include <string.h>
deckstatus deck_apply_update(Deck *deck, plr *snapshot) {
 if(!text_equal(snapshot->guild_id, text_view(deck->guild_id, deck->guild_id_size))) return deck_invalid;
 mtx_lock(&deck->state_mutex);
 if(atomic_load_explicit(&deck->stop_requested, memory_order_acquire)) {
  mtx_unlock(&deck->state_mutex);
  return deck_stopping;
 }
 const bool supersedes = !snapshot->has_track || !atomic_load_explicit(&deck->event_track, memory_order_acquire) ||
                         snapshot->src_rev != atomic_load_explicit(&deck->event_revision, memory_order_acquire) ||
                         (snapshot->has_voice ? snapshot->voice_gen : 0) != atomic_load_explicit(&deck->active_voice_gen, memory_order_acquire);
 if(deck_has_pending(deck)) {
  if(supersedes && !deck->pending_supersedes) {
   deck->pending_supersedes = true;
   deck_cancel_locked(deck);
  }
  mtx_unlock(&deck->state_mutex);
  return deck_full;
 }
 mtx_lock(&deck->event_mutex);
 const bool has_active_track = atomic_load_explicit(&deck->event_track, memory_order_relaxed);
 const uint64_t active_track_gen = atomic_load_explicit(&deck->event_gen, memory_order_relaxed);
 const bool needs_terminal = has_active_track && (!snapshot->has_track || snapshot->track_gen != active_track_gen);
 if(deck->events_resetting || !queue_fits(&deck->event_queue, needs_terminal)) {
  mtx_unlock(&deck->event_mutex);
  mtx_unlock(&deck->state_mutex);
  return deck_full;
 }
 if(needs_terminal) queue_reserve(&deck->event_queue, active_track_gen);
 mtx_unlock(&deck->event_mutex);
 atomic_store_explicit(&deck->pending_snapshot, snapshot, memory_order_release);
 deck->pending_supersedes = supersedes;
 if(supersedes) deck_cancel_locked(deck);
 mtx_unlock(&deck->state_mutex);
 deck_notify(deck);
 return deck_ok;
}
plr *deck_take_snapshot(Deck *deck) {
 if(!deck_has_pending(deck)) return nullptr;
 mtx_lock(&deck->state_mutex);
 plr *snapshot = atomic_load_explicit(&deck->pending_snapshot, memory_order_relaxed);
 atomic_store_explicit(&deck->pending_snapshot, nullptr, memory_order_relaxed);
 mtx_unlock(&deck->state_mutex);
 deck_schedule_ready(deck);
 return snapshot;
}
static bool deck_track_equal(const plr *left, const plr *right) {
 if(!left || !right || !left->has_track || !right->has_track) return false;
 return left->src_rev == right->src_rev && text_equal(left->encoded_track, right->encoded_track) && text_equal(left->wanted_rendition, right->wanted_rendition);
}
void deck_process(Deck *deck, plr *snapshot) {
 plr *previous = deck->current_snapshot;
 const bool same_track = deck_track_equal(previous, snapshot);
 const bool had_track = previous != nullptr && previous->has_track;
 const uint64_t prev_track_gen = had_track ? previous->track_gen : 0;
 const bool track_gen_changed = prev_track_gen != snapshot->track_gen;
 const bool track_changed = (!previous && snapshot->has_track) || (had_track != snapshot->has_track) || (had_track && snapshot->has_track && !same_track);
 const bool voice_changed = !previous || previous->has_voice != snapshot->has_voice || previous->voice_gen != snapshot->voice_gen;
 const bool reset_events = track_changed || (voice_changed && had_track);
 const uint64_t next_voice_gen = snapshot->has_voice ? snapshot->voice_gen : 0;
 const bool seek_changed = same_track && previous->seek_generation != snapshot->seek_generation;
 const bool range_changed = !previous || !range_equal(previous->source_range, snapshot->source_range);
 const bool end_changed = !previous || previous->end_time_ms != snapshot->end_time_ms || range_changed;
 const bool filters_changed = !previous || !deck_filters_equal(previous, snapshot);
 const bool levels_gen_changed = !previous || previous->levels_gen != snapshot->levels_gen;
 const bool previous_paused = previous != nullptr && previous->paused;
 const bool pause_changed = !previous || previous_paused != snapshot->paused || previous->pause_gen != snapshot->pause_gen;
 bool token_refreshed = false;
 bool pipe_moved = false;
 bool range_invalid = false;
 const bool reset_timing = track_changed || track_gen_changed || voice_changed || pause_changed || seek_changed;
 if(reset_timing) {
  if(!voice_changed) deck_stutter_flush(deck);
  deck->start_since = 0;
 }
 if(reset_events) {
  mtx_lock(&deck->event_mutex);
  deck->events_resetting = true;
  mtx_unlock(&deck->event_mutex);
 }
 if(track_changed) {
  deck->seek_pending = false;
  deck_drop_pipe(deck);
  deck_drop_cancel(deck, &deck->media_cancel);
  release_identity(deck);
  deck->recover_pos_ms = 0;
  deck->recovery_active = false;
 }
 if(voice_changed && !deck_drop_link(deck, next_voice_gen)) {
  deck_link_error(deck, "unable to safely replace the previous voice transport");
  if(had_track && !deck->track_completed) deck_emit_end(deck, track_changed ? (snapshot->has_track ? end_replaced : end_stopped) : end_failed, previous);
  if(reset_events) {
   mtx_lock(&deck->event_mutex);
   atomic_store_explicit(&deck->event_track, false, memory_order_release);
   deck->events_resetting = false;
   mtx_unlock(&deck->event_mutex);
  }
  player_free(snapshot);
  return;
 }
 if(track_changed && had_track && !deck->track_completed) deck_emit_end(deck, snapshot->has_track ? end_replaced : end_stopped, previous);
 if(track_changed) {
  deck->active_range = snapshot->source_range;
  deck->range_pinned = snapshot->source_range.present;
  dog_start_track(deck, false);
  deck->track_completed = false;
  deck->pipeline_eof = false;
  watchdog_set_position(deck, snapshot->position_ms);
  deck->cur_pos_ms = snapshot->position_ms;
  levels_new_track(deck);
 }
 deck->current_snapshot = snapshot;
 deck->active_track_gen = snapshot->track_gen;
 if(reset_timing) dog_note_frame(deck, deck_now_ms());
 mtx_lock(&deck->event_mutex);
 atomic_store_explicit(&deck->event_gen, snapshot->track_gen, memory_order_relaxed);
 atomic_store_explicit(&deck->event_revision, snapshot->src_rev, memory_order_release);
 atomic_store_explicit(&deck->event_track, snapshot->has_track, memory_order_release);
 deck->events_resetting = false;
 mtx_unlock(&deck->event_mutex);
 if(had_track && !track_changed && prev_track_gen != snapshot->track_gen) {
  release_terminal(deck, prev_track_gen);
  const deckevent superseded = {
  .kind = track_replaced,
  .track_gen = prev_track_gen,
  .voice_gen = atomic_load_explicit(&deck->active_voice_gen, memory_order_acquire),
  .link_gen = deck->link_gen,
  };
  deck_event_push(deck, &superseded);
 }
 deck->active_levels_gen = snapshot->levels_gen;
 if(deck->pipeline_loaded && levels_gen_changed) {
  deck_drop_levels(deck);
  levels_reset(deck);
  if(!reset_levels(deck)) deck_fail_pipe(deck);
 }
 if(!voice_changed) {
  atomic_store_explicit(&deck->active_voice_gen, next_voice_gen, memory_order_release);
  deck_prune_events(deck);
 }
 if(!track_changed && snapshot->source_range.present) {
  if(deck->active_range.present && !range_equal(deck->active_range, snapshot->source_range)) {
   deck_emit_error(deck, nullptr, "the pinned media source range changed during playback");
   deck_fail_pipe(deck);
   range_invalid = true;
  } else if(!deck->active_range.present) {
   deck->active_range = snapshot->source_range;
   deck->range_pinned = true;
   if(deck->pipeline_loaded && deck->last_sent_ms < deck->active_range.start_ms) {
    if(!deck_rewind_pipe(deck, deck->active_range.start_ms)) range_invalid = true;
    else {
     token_refreshed = true;
     pipe_moved = true;
    }
   }
  }
 }
 if(voice_changed) {
  const bool seek_pending = deck->seek_pending;
  if(seek_pending && seek_changed) deck->seek_pos_ms = snapshot->seek_to_ms;
  deck_prune_events(deck);
  reset_link_queue(deck);
  if(!track_changed && !deck->pipeline_loaded && (deck->recovery_active || deck->track_started)) {
   deck->recovery_active = true;
   deck->recover_pos_ms = seek_changed ? snapshot->seek_to_ms : seek_pending ? deck->seek_pos_ms : deck->last_sent_ms;
  }
  if(!track_changed && !range_invalid && deck->pipeline_loaded) {
   if(seek_changed || seek_pending) {
    if(seek_pending ? deck_commit_seek(deck) : deck_apply_seek(deck, snapshot->seek_to_ms)) {
     pipe_moved = true;
    } else if(deck->pipeline_loaded) {
     if(!deck_rewind_pipe(deck, deck->last_sent_ms)) range_invalid = true;
     else {
      token_refreshed = true;
      pipe_moved = true;
     }
    }
   } else if(!deck_rewind_pipe(deck, deck->last_sent_ms)) {
    range_invalid = true;
   } else {
    token_refreshed = true;
    pipe_moved = true;
   }
  } else if(deck->media_cancel) {
   deck_drop_cancel(deck, &deck->media_cancel);
  }
  if(deck->seek_pending) (void)deck_commit_seek(deck);
  if(snapshot->has_voice) deck_new_link(deck, snapshot);
 } else if(seek_changed && !track_changed && !range_invalid) {
  const bool already_started = snapshot->started_gen == snapshot->track_gen;
  const bool reopening = !deck->pipeline_loaded && (deck->recovery_active || deck->track_started || already_started);
  if(!deck_stage_seek(deck, snapshot->seek_to_ms)) {
   if(deck->seek_pending) {
    deck->seek_pos_ms = snapshot->seek_to_ms;
    pipe_moved = deck_commit_seek(deck);
   } else {
    pipe_moved = deck_apply_seek(deck, snapshot->seek_to_ms);
   }
  }
  if(pipe_moved && reopening) {
   if(already_started) dog_start_track(deck, true);
   deck->recovery_active = true;
   deck->recover_pos_ms = snapshot->seek_to_ms;
  }
 }
 if(snapshot->paused && deck->seek_pending) pipe_moved = deck_commit_seek(deck);
 if(!snapshot->has_track) {
  if(deck->pipeline_loaded) deck_drop_pipe(deck);
  deck_drop_cancel(deck, &deck->media_cancel);
  release_identity(deck);
  deck->recover_pos_ms = 0;
  deck->recovery_active = false;
  deck->range_pinned = false;
  dog_start_track(deck, false);
  release_terminal(deck, 0);
  deck->track_completed = false;
  deck->pipeline_eof = false;
 }
 if(deck->pipeline_loaded && !range_invalid) {
  if(end_changed) {
   bool cancel_ready = true;
   if(deck->media_cancel && !token_refreshed && cancel_wanted(deck->media_cancel)) {
    token_refreshed = cancel_ready = deck_renew_cancel(deck, &deck->media_cancel);
    if(!cancel_ready) deck_emit_error(deck, nullptr, "unable to refresh the media cancellation token");
   }
   if(!cancel_ready || !deck_apply_end(deck, snapshot)) {
    deck_fail_pipe(deck);
   } else {
    pipe_moved = true;
   }
  } else if(filters_changed && !pipe_moved) {
   const bool applied = deck_apply_filters(deck->pipeline, snapshot);
   if(!applied) {
    deck_emit_error(deck, nullptr, "unable to apply the updated playback filters");
    deck_fail_pipe(deck);
   } else {
    deck_drop_levels(deck);
    levels_reset(deck);
    if(!reset_levels(deck)) deck_fail_pipe(deck);
   }
  }
 }
 if(deck->pipeline_loaded && deck->media_cancel && !token_refreshed && cancel_wanted(deck->media_cancel)) {
  if(!deck_renew_cancel(deck, &deck->media_cancel)) {
   deck_emit_error(deck, nullptr, "unable to refresh the media cancellation token");
   deck_fail_pipe(deck);
  }
 } else if(!deck->pipeline_loaded && deck->media_cancel) {
  deck_drop_cancel(deck, &deck->media_cancel);
 }
 player_free(previous);
 if(pause_changed && !pipe_moved && !track_changed) {
  deck_drop_levels(deck);
  levels_reset(deck);
  if(deck->pipeline && !reset_levels(deck)) deck_fail_pipe(deck);
 }
 const bool interrupted = track_changed || voice_changed || seek_changed || end_changed || pipe_moved;
 if(pause_changed || (interrupted && deck->pause_pending)) {
  const unsigned ramp = snapshot->pause_ramp < 0 ? deck->pause_ramp_ms : (unsigned)snapshot->pause_ramp;
  const bool can_fade = ramp != 0 && !interrupted && deck->pipeline_loaded && !deck->pipeline_eof && !deck->track_completed && voice_link_ready(deck->transport);
  if(snapshot->paused) {
   if(interrupted || !previous_paused) {
    deck->pause_pending = can_fade && deck->track_started;
    if(deck->pause_pending) voice_guard_refill(deck->transport, ramp);
    if(deck->pipeline) pipeline_pause_ramp(deck->pipeline, deck->pause_pending ? ramp : 0, false);
   }
  } else {
   deck->pause_pending = false;
   if(previous_paused && deck->pipeline) pipeline_pause_ramp(deck->pipeline, can_fade ? ramp : 0, true);
  }
  voice_set_paused(deck->transport, snapshot->paused && !deck->pause_pending);
  if(pause_changed && snapshot->paused && !deck->pause_pending && deck->track_started) (void)deck_emit_update(deck, false, wall_ms());
 }
 deck_notify(deck);
}
