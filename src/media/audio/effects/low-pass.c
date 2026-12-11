// SPDX-License-Identifier: Apache-2.0
#include "low-pass.h"
#include "audio.h"
#include <math.h>
void lowpass_state_reset(low_pass_state *state) { *state = (low_pass_state){.smoothing = state->smoothing}; }
void apply_lowpass(float *pcm, low_pass_state *state) {
 if(state->smoothing <= 1.0f) return;
 const float inv_smoothing = 1.0f / state->smoothing;
 size_t first_pair = 0;
 if(!state->initialized) {
  const float left = pcm[0];
  const float right = pcm[1];
  state->value[0] = left;
  state->value[1] = right;
  state->initialized = true;
  state->value[0] += (left - state->value[0]) / state->smoothing;
  state->value[1] += (right - state->value[1]) / state->smoothing;
  pcm[0] = state->value[0];
  pcm[1] = state->value[1];
  first_pair = 1;
 }
 float filtered_left = state->value[0];
 float filtered_right = state->value[1];
 for(size_t pair = first_pair; pair < framesamples; ++pair) {
  const size_t index = pair * 2U;
  const float left = pcm[index];
  const float right = pcm[index + 1U];
  filtered_left += (left - filtered_left) * inv_smoothing;
  filtered_right += (right - filtered_right) * inv_smoothing;
  pcm[index] = filtered_left;
  pcm[index + 1U] = filtered_right;
 }
 state->value[0] = filtered_left;
 state->value[1] = filtered_right;
}
