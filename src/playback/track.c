// SPDX-License-Identifier: Apache-2.0
#include "track.h"
#include <stdckdint.h>
#include "log/log.h"
#include "webcurl.h"
#include <inttypes.h>
#include "audio.h"
#include "../protocol/filters.h"
bool resolve_end_time(int64_t player_end_time, bool has_src_end, int64_t src_end_time, int64_t *eff_end_time) {
 if(!player_end_time && !has_src_end) return false;
 *eff_end_time = has_src_end && (!player_end_time || src_end_time < player_end_time) ? src_end_time : player_end_time;
 return true;
}
int64_t advance_position(int64_t frame_position, int64_t frame_duration_ms, bool has_end_time, int64_t end_time) {
 int64_t next_position;
 if(ckd_add(&next_position, frame_position, frame_duration_ms)) next_position = frame_duration_ms > 0 ? INT64_MAX : INT64_MIN;
 return has_end_time && next_position > end_time ? end_time : next_position;
}
bool deck_track_view(const plr *snapshot, trackref *view) {
 if(!snapshot || !snapshot->has_track || !track_range_ok(&snapshot->track)) return false;
 if(snapshot->track.audio_track_count && !snapshot->track.audio_tracks) return false;
 *view = snapshot->track;
 view->position_ms = snapshot->position_ms;
 if(snapshot->source_range.present) {
  if((view->has_source_range && (snapshot->source_range.start_ms != view->source_start_ms || snapshot->source_range.end_ms != view->source_end_ms)) ||
     snapshot->source_range.start_ms < 0 || snapshot->source_range.end_ms <= snapshot->source_range.start_ms)
   return false;
  view->has_source_range = true;
  view->source_start_ms = snapshot->source_range.start_ms;
  view->source_end_ms = snapshot->source_range.end_ms;
 }
 if(view->has_source_range && view->position_ms < view->source_start_ms) view->position_ms = view->source_start_ms;
 return true;
}
bool deck_track_range(trackref *track, trackrange snapshot_range, trackrange *resolved_range) {
 if(snapshot_range.present && (snapshot_range.start_ms < 0 || snapshot_range.end_ms <= snapshot_range.start_ms)) return false;
 const trackrange encoded = {track->has_source_range, track->source_start_ms, track->source_end_ms};
 if(encoded.present && snapshot_range.present && !range_equal(encoded, snapshot_range)) return false;
 const trackrange selected = encoded.present ? encoded : snapshot_range.present ? snapshot_range : (trackrange){};
 track->has_source_range = selected.present;
 track->source_start_ms = selected.start_ms;
 track->source_end_ms = selected.end_ms;
 *resolved_range = selected;
 return true;
}
bool deck_seekable(const plr *snapshot, int64_t position_ms) {
 if(!snapshot->has_track || snapshot->track.stream || !snapshot->track.seekable || position_ms < 0 || position_ms > snapshot->track.length_ms || !track_range_ok(&snapshot->track))
  return false;
 if(snapshot->track.has_source_range && (position_ms < snapshot->track.source_start_ms || position_ms >= snapshot->track.source_end_ms)) return false;
 if(snapshot->source_range.present) {
  if(snapshot->source_range.end_ms <= snapshot->source_range.start_ms) return false;
  const trackrange range = range_limits(snapshot->source_range, snapshot->track.length_ms);
  if(position_ms < range.start_ms || position_ms > range.end_ms) return false;
 }
 return true;
}
seek_outcome deck_seek(const plr *snapshot, media_pipeline *pipeline, int64_t cur_pos_ms, int64_t wanted_pos_ms, bool rewind, media_error_view *error) {
 *error = (media_error_view){};
 if(!pipeline || cur_pos_ms < 0 || !snapshot->has_track || !snapshot->encoded_track.size || !snapshot->track_gen) return seek_unchanged;
 if(!deck_seekable(snapshot, wanted_pos_ms)) return seek_unchanged;
 const int64_t started = webcurl_now_ms();
 const seek_outcome outcome = pipeline_seek(pipeline, wanted_pos_ms, error);
 const int64_t ms = webcurl_now_ms() - started;
 const bool slow = !rewind && outcome == seek_completed && ms >= 450;
 if(slow || outcome != seek_completed) {
  log_line(log_warn, "player", "%s · %.*s · %" PRId64 ":%02" PRId64 " → %" PRId64 ":%02" PRId64 "%s · %s",
           rewind ? "rewind"
           : slow ? "slow seek"
                  : "seek",
           (int)snapshot->guild_id.size, snapshot->guild_id.data, cur_pos_ms / 60000, cur_pos_ms / 1000 % 60, wanted_pos_ms / 60000, wanted_pos_ms / 1000 % 60,
           outcome == seek_completed ? "" : " · failed", log_ms(ms).text);
 }
 return outcome;
}
bool deck_filters_equal(const plr *left, const plr *right) {
 return left->volume == right->volume && left->bitrate == right->bitrate && left->filter_ramp == right->filter_ramp && filters_equal(&left->filters, &right->filters) &&
        left->audio_levels == right->audio_levels;
}
bool deck_apply_filters(media_pipeline *pipeline, const plr *snapshot) {
 if(snapshot->filter_ramp >= 0 && pipeline_set_smoothing(pipeline, ((uint32_t)snapshot->filter_ramp + frame_ms - 1U) / frame_ms) != result_ok) return false;
 pipeline_set_volume(pipeline, snapshot->volume);
 if(snapshot->bitrate && pipeline_set_bitrate(pipeline, snapshot->bitrate) != result_ok) return false;
 if(!pipeline_filters(pipeline, &snapshot->filters)) return false;
 pipeline_enable_levels(pipeline, snapshot->audio_levels);
 return true;
}
