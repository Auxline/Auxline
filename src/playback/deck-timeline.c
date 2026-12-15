// SPDX-License-Identifier: Apache-2.0
#include "deck-timeline.h"
#include "audio-levels.h"
#include "deck-events.h"
#include "deck-filters.h"
#include "deck-media.h"
#include "seek.h"
#include "timeline.h"
void deck_fail_pipe(Deck *deck) {
 deck_emit_end(deck, end_failed, deck->current_snapshot);
 deck_drop_pipe(deck);
 deck_drop_cancel(deck, &deck->media_cancel);
}
bool reset_levels(Deck *deck) {
 if(!deck->pipeline) {
  deck_emit_error(deck, nullptr, "unable to reset the audio levels window");
  return false;
 }
 pipeline_reset_levels(deck->pipeline);
 return true;
}
bool deck_in_range(const Deck *deck, int64_t position_ms) {
 const trackrange range = deck->active_range.present ? deck->active_range : (deck->current_snapshot != nullptr ? deck->current_snapshot->source_range : (trackrange){});
 return !range.present || (position_ms >= range.start_ms && position_ms < range.end_ms);
}
bool deck_apply_end(Deck *deck, const plr *snapshot) {
 if(!deck->pipeline || !deck->pipeline_loaded) return true;
 int64_t eff_end_time = 0;
 const bool has_eff_end = resolve_end_time(snapshot->end_time_ms, deck->active_range.present, deck->active_range.end_ms, &eff_end_time);
 const int64_t resume_position = resume_pos(deck);
 pending_frame_set(deck, false);
 deck_drop_levels(deck);
 levels_reset(deck);
 if(!reset_levels(deck)) return false;
 bool continues = false;
 media_error_view error = {};
 const media_result status = pipeline_set_end(deck->pipeline, has_eff_end, eff_end_time, resume_position, &continues, &error);
 if(status != result_ok) {
  deck_emit_error(deck, &error, "unable to update the playback end time");
  return false;
 }
 deck->last_frame_ms = 0;
 deck->pipeline_eof = !continues;
 if(!deck_apply_filters(deck->pipeline, snapshot)) {
  deck_emit_error(deck, nullptr, "unable to restore playback filters after updating the end time");
  return false;
 }
 return reset_levels(deck);
}
static void deck_restore_seek(Deck *deck, int64_t position_ms) {
 deck->cur_pos_ms = position_ms;
 if(deck->current_snapshot) deck->current_snapshot->position_ms = position_ms;
 if(deck->recovery_active) deck->recover_pos_ms = position_ms;
 watchdog_set_position(deck, position_ms);
}
static void deck_drop_queued(Deck *deck) {
 reset_link_queue(deck);
 deck->stale_frames = deck->frame_pos_count;
 deck->levels_queued = deck->levels_sent;
 levels_reset(deck);
 deck_drop_levels(deck);
}
static unsigned seek_ramp_ms(const Deck *deck) {
 const int override = deck->current_snapshot->seek_ramp;
 return override < 0 ? deck->seek_ramp_ms : (unsigned) override;
}
bool deck_stage_seek(Deck *deck, int64_t position_ms) {
 const unsigned duration_ms = seek_ramp_ms(deck);
 if(!duration_ms || !deck->pipeline_loaded || deck->pipeline_eof || deck->track_completed || !deck->transport || deck->current_snapshot->paused ||
    !voice_link_ready(deck->transport) || position_ms == deck->current_snapshot->track.length_ms || !deck_in_range(deck, position_ms) ||
    !deck_seekable(deck->current_snapshot, position_ms))
  return false;
 if(!deck->seek_pending) {
  voice_guard_refill(deck->transport, duration_ms);
  pipeline_seek_ramp(deck->pipeline, duration_ms, false);
 }
 deck->seek_pos_ms = position_ms;
 deck->seek_pending = true;
 return true;
}
bool deck_commit_seek(Deck *deck) {
 deck->seek_pending = false;
 if(deck->pipeline) pipeline_seek_ramp(deck->pipeline, seek_ramp_ms(deck), true);
 return deck_apply_seek(deck, deck->seek_pos_ms);
}
static bool restore_after_seek(Deck *deck, const char *message) {
 deck->pipeline_eof = false;
 deck->track_completed = false;
 deck->last_report_ms = deck_now_ms();
 dog_note_frame(deck, deck->last_report_ms);
 if(!deck_apply_filters(deck->pipeline, deck->current_snapshot)) {
  deck_emit_error(deck, nullptr, message);
  deck_fail_pipe(deck);
  return false;
 }
 return true;
}
bool deck_apply_seek(Deck *deck, int64_t position_ms) {
 if(!deck->current_snapshot || !deck->current_snapshot->has_track || !deck->current_snapshot->track.seekable || deck->current_snapshot->track.stream || position_ms < 0 ||
    !deck_in_range(deck, position_ms)) {
  deck_restore_seek(deck, deck->last_sent_ms);
  deck_emit_seek(deck, deck->last_sent_ms, false);
  return false;
 }
 if(position_ms > 0 && position_ms == deck->current_snapshot->track.length_ms) {
  deck_drop_queued(deck);
  deck_restore_seek(deck, position_ms);
  deck->pipeline_eof = true;
  deck->track_completed = false;
  deck_emit_seek(deck, position_ms, true);
  return true;
 }
 if(!deck->pipeline_loaded || !deck->pipeline) {
  deck_drop_queued(deck);
  deck_drop_cancel(deck, &deck->media_cancel);
  watchdog_set_position(deck, position_ms);
  deck->cur_pos_ms = position_ms;
  deck->current_snapshot->position_ms = position_ms;
  deck->pipeline_eof = false;
  deck->track_completed = false;
  dog_note_frame(deck, deck_now_ms());
  deck_emit_seek(deck, position_ms, true);
  return true;
 }
 if(!deck_renew_cancel(deck, &deck->media_cancel)) {
  deck_emit_error(deck, nullptr, "unable to refresh the media cancellation token for seek");
  deck_emit_seek(deck, deck->last_sent_ms, false);
  deck_fail_pipe(deck);
  return false;
 }
 media_error_view error = {};
 const seek_outcome seek_result = deck_seek(deck->current_snapshot, deck->pipeline, deck->last_sent_ms, position_ms, false, &error);
 if(seek_result == seek_reset && (deck_is_stopping(deck) || deck_has_pending(deck))) {
  deck_drop_queued(deck);
  deck->recover_pos_ms = position_ms;
  deck->recovery_active = true;
  deck_close_audio(deck);
  deck_drop_cancel(deck, &deck->media_cancel);
  return false;
 }
 if(seek_result != seek_completed) {
  deck_restore_seek(deck, deck->last_sent_ms);
  deck_emit_seek(deck, deck->last_sent_ms, false);
  if(seek_result == seek_reset) {
   deck_emit_error(deck, &error, "the media pipeline was invalidated during seek");
   deck_fail_pipe(deck);
  }
  return false;
 }
 deck_drop_queued(deck);
 deck_restore_seek(deck, position_ms);
 if(!restore_after_seek(deck, "unable to restore playback filters after seeking")) return false;
 if(!reset_levels(deck)) {
  deck_emit_seek(deck, position_ms, false);
  deck_fail_pipe(deck);
  return false;
 }
 deck_emit_seek(deck, position_ms, true);
 return true;
}
bool deck_rewind_pipe(Deck *deck, int64_t position_ms) {
 reset_link_queue(deck);
 if(!deck->pipeline_loaded || !deck->pipeline) {
  watchdog_set_position(deck, position_ms);
  deck->cur_pos_ms = position_ms;
  if(deck->current_snapshot) deck->current_snapshot->position_ms = position_ms;
  if(deck->recovery_active || deck->track_started) {
   deck->recovery_active = true;
   deck->recover_pos_ms = position_ms;
  }
  deck->pipeline_eof = false;
  deck->track_completed = false;
  dog_note_frame(deck, deck_now_ms());
  return true;
 }
 if(!deck->current_snapshot || !deck->current_snapshot->track.seekable || deck->current_snapshot->track.stream || !deck_in_range(deck, position_ms)) {
  deck_emit_error(deck, nullptr, "the active source cannot resume after a voice transport change");
  deck_fail_pipe(deck);
  return false;
 }
 if(!deck_renew_cancel(deck, &deck->media_cancel)) {
  deck_emit_error(deck, nullptr, "unable to refresh the media cancellation token");
  deck_fail_pipe(deck);
  return false;
 }
 media_error_view error = {};
 const seek_outcome seek_result = deck_seek(deck->current_snapshot, deck->pipeline, deck->last_sent_ms, position_ms, true, &error);
 if(seek_result != seek_completed) {
  deck_emit_error(deck, &error, "unable to resume the media pipeline at its last sent position");
  deck_fail_pipe(deck);
  return false;
 }
 watchdog_set_position(deck, position_ms);
 deck->cur_pos_ms = position_ms;
 deck->current_snapshot->position_ms = position_ms;
 deck_drop_levels(deck);
 if(!restore_after_seek(deck, "unable to restore playback filters after resuming")) return false;
 if(reset_levels(deck)) return true;
 deck_fail_pipe(deck);
 return false;
}
bool deck_recover(Deck *deck) {
 if(!deck->pipeline_loaded || !deck->pipeline || !deck->current_snapshot || (deck->current_snapshot->track.seekable && !deck->current_snapshot->track.stream))
  return deck_rewind_pipe(deck, deck->last_sent_ms);
 reset_link_queue(deck);
 deck_drop_levels(deck);
 if(reset_levels(deck)) return true;
 deck_fail_pipe(deck);
 return false;
}
