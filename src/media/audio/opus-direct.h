// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "pipeline-control.h"
enum { gap_tolerance = 96 };
static inline bool pass_dry(const media_pipeline *p) {
 return p->effects.volume_percent == 100 && !p->timescale && p->effects.reverb.mix == 0.0f && p->effects.low_pass.smoothing <= 1.0f && p->effects.rotation.rotation_hz == 0.0f &&
        !distortion_on(&p->effects.distortion) && !p->effects.vibrato.enabled && p->effects.tremolo.depth == 0.0f && !p->effects.equalizer.enabled && !p->visualization.enabled &&
        mix_identity(&p->effects.channel_mix) && !p->has_play_end && !p->fade_frames && !p->seek_ramp && p->pause_ramp == 0;
}
static inline bool can_pass(const media_pipeline *p) {
 return p->seekable && !p->src_end_sample && p->info->codec == codec_opus && p->info->channels == pcm_channels && !p->info->opus_gain_q8 && p->info->mapping_family == 0;
}
media_result pass_frame(media_pipeline *p, media_frame_view *frame, bool *handled, media_error_view *error);
