// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static inline void expand_mono(float *out, const float *in, size_t frames) {
 while(frames--) out[frames * 2] = out[frames * 2 + 1] = in[frames];
}
typedef struct speaker_layout {
 uint32_t channels;
 uint32_t canonical_from_src[8];
 bool back_center;
} speaker_layout;
bool wave_layout(uint32_t channels, uint32_t mask, speaker_layout *layout);
bool downmix_stereo(const speaker_layout *layout, const float *source, size_t source_count, float *left, float *right);
bool compact_stereo(float *samples, size_t sample_count, size_t frames, uint32_t channels);
