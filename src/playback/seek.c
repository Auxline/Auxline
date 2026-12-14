// SPDX-License-Identifier: Apache-2.0
#include "seek.h"
#include "log/log.h"
#include "webcurl.h"
#include <inttypes.h>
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
