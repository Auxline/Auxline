// SPDX-License-Identifier: Apache-2.0
#include "track.h"
#include "log/log.h"
#include "webcurl.h"
#include <inttypes.h>
#include "audio.h"
#include "../protocol/filters.h"
bool deck_seekable(const plr *snapshot, int64_t position_ms) {
 if(!snapshot->track) return false;
 const trackref *track = &snapshot->track->view;
 return track->seekable && position_ms >= 0 && position_ms <= track->length_ms && track_in_range(track, position_ms);
}
seek_outcome deck_seek(const plr *snapshot, media_pipeline *pipeline, int64_t cur_pos_ms, int64_t wanted_pos_ms, bool rewind, media_error_view *error) {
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
 if(snapshot->filter_ramp >= 0) pipeline_set_smoothing(pipeline, ((uint32_t)snapshot->filter_ramp + frame_ms - 1U) / frame_ms);
 pipeline_set_volume(pipeline, snapshot->volume);
 if(snapshot->bitrate) pipeline_set_bitrate(pipeline, snapshot->bitrate);
 if(!pipeline_filters(pipeline, &snapshot->filters)) return false;
 pipeline_enable_levels(pipeline, snapshot->audio_levels);
 return true;
}
