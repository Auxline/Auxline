// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include "../session/registry.h"
#include "../media/media.h"
static inline int64_t deck_end_time(const plr *snapshot) {
 const int64_t end = snapshot->end_time_ms;
 const trackref *track = &snapshot->track->view;
 if(track->has_source_range && (!end || track->source_end_ms < end)) return track->source_end_ms;
 return end;
}
bool deck_seekable(const plr *snapshot, int64_t position_ms);
seek_outcome deck_seek(const plr *snapshot, media_pipeline *pipeline, int64_t cur_pos_ms, int64_t wanted_pos_ms, bool rewind, media_error_view *error);
bool deck_filters_equal(const plr *left, const plr *right);
bool deck_apply_filters(media_pipeline *pipeline, const plr *snapshot);
