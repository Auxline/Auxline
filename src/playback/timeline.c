// SPDX-License-Identifier: Apache-2.0
#include "timeline.h"
#include <stdckdint.h>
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
