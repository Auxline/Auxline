// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static inline void expand_mono(float *out, const float *in, size_t frames) {
 while(frames--) out[frames * 2] = out[frames * 2 + 1] = in[frames];
}
void downmix_aac(float *samples, const int16_t *pcm, size_t frames, uint32_t channels);
void compact_stereo(float *samples, size_t frames, uint32_t channels);
