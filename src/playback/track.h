// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include "../session/registry.h"
#include "../media/media.h"
bool resolve_end_time(int64_t player_end_time, bool has_src_end, int64_t src_end_time, int64_t *eff_end_time);
int64_t advance_position(int64_t frame_position, int64_t frame_duration_ms, bool has_end_time, int64_t end_time);
bool deck_track_view(const plr *snapshot, trackref *view);
bool deck_track_range(trackref *track, trackrange snapshot_range, trackrange *resolved_range);
bool deck_seekable(const plr *snapshot, int64_t position_ms);
seek_outcome deck_seek(const plr *snapshot, media_pipeline *pipeline, int64_t cur_pos_ms, int64_t wanted_pos_ms, bool rewind, media_error_view *error);
bool deck_filters_equal(const plr *left, const plr *right);
bool deck_apply_filters(media_pipeline *pipeline, const plr *snapshot);
