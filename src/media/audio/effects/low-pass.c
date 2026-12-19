// SPDX-License-Identifier: Apache-2.0
#include "low-pass.h"
#include "audio.h"
void lowpass_state_reset(low_pass_state *state) { *state = (low_pass_state){.smoothing = state->smoothing}; }
void apply_lowpass(float *pcm, low_pass_state *state) {
 if(state->smoothing <= 1.0f) return;
 const float inv_smoothing = 1.0f / state->smoothing;
 size_t first_pair = 0;
 if(!state->initialized) {
  for(size_t channel = 0; channel < pcm_channels; ++channel) {
   const float value = pcm[channel];
   state->value[channel] = pcm[channel] = value + (value - value) / state->smoothing;
  }
  state->initialized = true;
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
