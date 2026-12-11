// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include "../pcm.h"
#include <math.h>
void apply_distortion(float *pcm, const media_distortion *state) {
 if(!distortion_on(state)) return;
 for(size_t index = 0; index < mixed_samples; ++index) {
  const float sample = pcm[index];
  const float sample_sin = state->sin_offset + (float)sin((double)(sample * state->sin_scale));
  const float sample_cos = state->cos_offset + (float)cos((double)(sample * state->cos_scale));
  const float sample_tan = state->tan_offset + (float)tan((double)(sample * state->tan_scale));
  const float result = state->offset + state->scale * sample_sin * sample_cos * sample_tan;
  pcm[index] = isnan(result) ? 0.0f : pcm_clamp_unit(result);
 }
}
