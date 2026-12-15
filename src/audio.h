// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <math.h>
#include <stdint.h>
typedef struct stereomix {
 float left_to_left;
 float left_to_right;
 float right_to_left;
 float right_to_right;
} stereomix;
typedef struct media_distortion {
 float sin_offset;
 float sin_scale;
 float cos_offset;
 float cos_scale;
 float tan_offset;
 float tan_scale;
 float offset;
 float scale;
} media_distortion;
static constexpr uint32_t pcm_rate = 48000;
static constexpr uint32_t pcm_channels = 2;
static constexpr uint32_t framesamples = 960;
static constexpr uint32_t mixed_samples = framesamples * pcm_channels;
static constexpr uint32_t frame_ms = 20;
static constexpr uint32_t eq_bands = 15;
static constexpr uint32_t meterring = 9600;
static inline bool valid_gain(float gain) { return gain >= -0.25f && gain <= 1.0f; }
static inline bool valid_modulation(float frequency, float depth) {
 return isfinite(frequency) && frequency >= 0.0f && depth >= 0.0f && depth <= 1.0f && (depth == 0.0f || frequency > 0.0f);
}
static inline bool valid_distortion(const media_distortion *d) {
 return fabsf(d->sin_offset) <= 1000.0f && fabsf(d->sin_scale) <= 1000.0f && fabsf(d->cos_offset) <= 1000.0f && fabsf(d->cos_scale) <= 1000.0f && fabsf(d->tan_offset) <= 1000.0f &&
        fabsf(d->tan_scale) <= 1000.0f && fabsf(d->offset) <= 1000.0f && fabsf(d->scale) <= 1000.0f;
}
enum { opus_min_bps = 32000, opus_max_bps = 256'000, opus_byte_rate = 400, opus_enc_max = (opus_max_bps + opus_byte_rate / 2) / opus_byte_rate };
