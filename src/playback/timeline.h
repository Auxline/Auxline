// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
bool resolve_end_time(int64_t player_end_time, bool has_src_end, int64_t src_end_time, int64_t *eff_end_time);
int64_t advance_position(int64_t frame_position, int64_t frame_duration_ms, bool has_end_time, int64_t end_time);
