// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
static inline float pcm_clamp_unit(float value) {
 if(value < -1.0f) return -1.0f;
 if(value > 1.0f) return 1.0f;
 return value;
}
bool finite_pcm(const float *samples, size_t sample_count);
