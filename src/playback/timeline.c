// SPDX-License-Identifier: Apache-2.0
#include "timeline.h"
bool resolve_end_time(int64_t player_end_time, bool has_src_end, int64_t src_end_time, int64_t *eff_end_time) {
 const bool has_player_end = player_end_time != 0;
 if(!has_player_end && !has_src_end) return false;
 int64_t selected = has_player_end ? player_end_time : src_end_time;
 if(has_src_end && (!has_player_end || src_end_time < selected)) selected = src_end_time;
 *eff_end_time = selected;
 return true;
}
int64_t advance_position(int64_t frame_position, int64_t frame_duration_ms, bool has_end_time, int64_t end_time) {
 int64_t next_position;
 if(frame_duration_ms > 0 && frame_position > INT64_MAX - frame_duration_ms) next_position = INT64_MAX;
 else if(frame_duration_ms < 0 && frame_position < INT64_MIN - frame_duration_ms) next_position = INT64_MIN;
 else next_position = frame_position + frame_duration_ms;
 return has_end_time && next_position > end_time ? end_time : next_position;
}
