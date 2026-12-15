// SPDX-License-Identifier: Apache-2.0
#include "deck-filters.h"
#include "audio.h"
#include "../protocol/filters.h"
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
