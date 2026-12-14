// SPDX-License-Identifier: Apache-2.0
#include "deck-media.h"
#include <stddefer.h>
#include "audio-levels.h"
#include "deck-events.h"
#include "deck-filters.h"
#include "timeline.h"
#include "track.h"
#include <string.h>
void deck_cancel_locked(Deck *deck) { cancel_request(deck->active_cancel); }
static void deck_set_cancel(Deck *deck, cancel_token *token) {
 mtx_lock(&deck->state_mutex);
 deck->active_cancel = token;
 if((deck_has_pending(deck) && deck->pending_supersedes) || atomic_load_explicit(&deck->stop_requested, memory_order_acquire)) cancel_request(token);
 mtx_unlock(&deck->state_mutex);
}
cancel_token *deck_new_cancel(Deck *deck) {
 cancel_token *token = nullptr;
 if(cancel_create(&token) != result_ok || !token) return nullptr;
 deck_set_cancel(deck, token);
 return token;
}
void deck_drop_cancel(Deck *deck, cancel_token **token_pointer) {
 if(!*token_pointer) return;
 cancel_token *token = *token_pointer;
 mtx_lock(&deck->state_mutex);
 if(deck->active_cancel == token) deck->active_cancel = nullptr;
 mtx_unlock(&deck->state_mutex);
 cancel_release(token);
 *token_pointer = nullptr;
}
void release_identity(Deck *deck) {
 free(deck->playback_identity);
 deck->playback_identity = nullptr;
}
bool deck_renew_cancel(Deck *deck, cancel_token **token_pointer) {
 if(!*token_pointer) return false;
 cancel_token *next = nullptr;
 if(cancel_create(&next) != result_ok || !next) return false;
 if(deck->pipeline && pipeline_set_cancel(deck->pipeline, next) != result_ok) {
  cancel_release(next);
  return false;
 }
 cancel_token *previous = *token_pointer;
 deck_set_cancel(deck, next);
 cancel_release(previous);
 *token_pointer = next;
 return true;
}
static void release_pipe_inner(Deck *deck, bool reset_transport) {
 if(reset_transport) reset_link_queue(deck);
 pipeline_release(deck->pipeline);
 deck->pipeline = nullptr;
 deck_drop_levels(deck);
 deck->pipeline_loaded = false;
 deck->last_frame_ms = 0;
 deck->pipeline_eof = false;
 pending_frame_set(deck, false);
 deck_dog_publish(deck, true, false);
}
void deck_drop_pipe(Deck *deck) { release_pipe_inner(deck, true); }
void deck_close_audio(Deck *deck) { release_pipe_inner(deck, false); }
static bool load_cancelled(Deck *deck) {
 if(deck_is_stopping(deck)) return true;
 mtx_lock(&deck->state_mutex);
 defer mtx_unlock(&deck->state_mutex);
 return deck_has_pending(deck) && deck->pending_supersedes;
}
static bool deck_net_error(const media_error_view *error) { return error->detail.data != nullptr && error->code == error_network; }
int64_t resume_pos(const Deck *deck) {
 if(deck->has_pending_frame) return (int64_t)(deck->pending_frame.sample_pos / (pcm_rate / 1000U));
 if(deck->frame_pos_count) {
  const size_t last = (deck->frame_pos_head + deck->frame_pos_count - 1U) % 8U;
  return deck->frame_ends[last];
 }
 return deck->last_sent_ms;
}
static bool deck_ensure_pipe(Deck *deck) {
 if(deck->pipeline) return true;
 const media_result status = pipeline_create((int32_t)deck->opus_bitrate, deck->fade_frames, &deck->pipeline);
 if(status != result_ok) {
  deck_emit_error(deck, nullptr, "unable to create the playback pipeline");
  deck->pipeline = nullptr;
  return false;
 }
 return true;
}
bool deck_load_track(Deck *deck) {
 if(!deck->current_snapshot || !deck->current_snapshot->has_track) return false;
 const bool recovering = deck->recovery_active;
 if(!deck_ensure_pipe(deck)) return false;
 if(!deck->media_cancel) {
  deck->media_cancel = deck_new_cancel(deck);
  if(!deck->media_cancel) {
   deck_emit_error(deck, nullptr, "unable to create a media cancellation token");
   return false;
  }
 }
 trackref track_view = {};
 if(!deck_track_view(deck->current_snapshot, &track_view)) {
  deck_emit_error(deck, nullptr, "the selected track metadata is invalid");
  return false;
 }
 if(recovering) track_view.position_ms = deck->recover_pos_ms;
 const bool retryable_source = !text_is(deck->current_snapshot->track.source_name, "http") && !text_is(deck->current_snapshot->track.source_name, "local");
 const unsigned int max_attempts = retryable_source ? 3 : 1;
 bool try_range_pinned = false;
 trackrange try_range = {};
 media_result status = internal_error;
 media_reference *reference = nullptr;
 media_error_view error = {};
 uint32_t format = 0;
 for(unsigned int attempt = 0; attempt < max_attempts; ++attempt) {
  if(load_cancelled(deck)) return false;
  if(!deck->playback_identity) {
   media_play_id *selected = nullptr;
   status = catalog_select_play(deck->catalog, &track_view, deck->media_cancel, &selected, &error);
   if(status == result_ok && selected && !load_cancelled(deck)) {
    deck->playback_identity = selected;
   } else {
    free(selected);
    if(status == result_ok && selected) return false;
   }
  } else {
   status = result_ok;
  }
  if(status == result_ok && !deck->playback_identity) status = internal_error;
  if(status == result_ok) {
   const strview rendition = deck->current_snapshot->wanted_rendition;
   status = catalog_resolve_play(deck->playback_identity, format, deck->media_cancel, rendition, &reference, &error);
  }
  if(status != result_ok || !reference) {
   media_ref_release(reference);
   reference = nullptr;
   if(load_cancelled(deck)) return false;
   if(status != result_cancelled && attempt + 1U < max_attempts && deck_net_error(&error)) {
    error = (media_error_view){};
    continue;
   }
   if(status != result_cancelled) deck_emit_error(deck, &error, "unable to resolve the selected media source");
   return false;
  }
  if(load_cancelled(deck)) {
   media_ref_release(reference);
   return false;
  }
  error = (media_error_view){};
  const ref_view *media = reference_view(reference);
  if(!media->input) {
   media_ref_release(reference);
   if(!load_cancelled(deck)) deck_emit_error(deck, nullptr, "the selected source did not provide a readable media input");
   return false;
  }
  trackrange resolved_range = {};
  if(!deck_track_range(&track_view, media, deck->current_snapshot->source_range, &resolved_range) || (deck->range_pinned && !range_equal(deck->active_range, resolved_range)) ||
     (try_range_pinned && !range_equal(try_range, resolved_range))) {
   media_ref_release(reference);
   if(!load_cancelled(deck)) deck_emit_error(deck, nullptr, "the resolved media source range changed during playback");
   return false;
  }
  if(load_cancelled(deck)) {
   media_ref_release(reference);
   return false;
  }
  if(!try_range_pinned) {
   try_range = resolved_range;
   try_range_pinned = true;
  }
  if(resolved_range.present && track_view.position_ms < resolved_range.start_ms) track_view.position_ms = resolved_range.start_ms;
  int64_t eff_end_time = 0;
  const bool has_eff_end = resolve_end_time(deck->current_snapshot->end_time_ms, resolved_range.present, resolved_range.end_ms, &eff_end_time);
  if(has_eff_end && track_view.position_ms >= eff_end_time) {
   media_ref_release(reference);
   if(load_cancelled(deck)) return false;
   if(!deck->range_pinned) {
    deck->active_range = try_range;
    deck->range_pinned = true;
   }
   deck->pipeline_eof = true;
   deck->recovery_active = false;
   deck->recover_pos_ms = 0;
   deck_drop_cancel(deck, &deck->media_cancel);
   if(!recovering) {
    watchdog_set_position(deck, eff_end_time);
    deck->cur_pos_ms = eff_end_time;
    deck->current_snapshot->position_ms = eff_end_time;
    deck_emit_end(deck, end_finished, deck->current_snapshot);
   }
   return true;
  }
  const bool has_expected_size = (media->flags & media_has_len) != 0;
  status =
  pipeline_load(deck->pipeline, &track_view, has_expected_size, has_expected_size ? media->content_length : 0, has_eff_end, eff_end_time, media->input, deck->media_cancel, &error);
  media_ref_release(reference);
  reference = nullptr;
  if(status != result_ok) {
   if(load_cancelled(deck)) return false;
   if(status != result_cancelled && attempt + 1U < max_attempts && deck_net_error(&error)) {
    error = (media_error_view){};
    ++format;
    deck_close_audio(deck);
    if(!deck_ensure_pipe(deck)) return false;
    continue;
   }
   if(status != result_cancelled) deck_emit_error(deck, &error, "unable to load the selected media source");
   return false;
  }
  error = (media_error_view){};
  if(load_cancelled(deck)) {
   deck_close_audio(deck);
   return false;
  }
  if(!deck->range_pinned) {
   deck->active_range = try_range;
   deck->range_pinned = true;
  }
  deck->pipeline_loaded = true;
  deck->pipeline_eof = false;
  deck->track_completed = false;
  pending_frame_set(deck, false);
  if(!recovering) {
   watchdog_set_position(deck, track_view.position_ms);
   deck->cur_pos_ms = deck->last_sent_ms;
   deck->current_snapshot->position_ms = track_view.position_ms;
   deck->frame_pos_head = 0;
   deck->frame_pos_count = 0;
  }
  deck->recovery_active = false;
  deck->recover_pos_ms = 0;
  deck->last_report_ms = deck_now_ms();
  dog_note_frame(deck, deck->last_report_ms);
  if(!deck_apply_filters(deck->pipeline, deck->current_snapshot)) {
   deck_emit_error(deck, nullptr, "unable to apply the requested playback filters");
   return false;
  }
  return true;
 }
 return false;
}
