// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include <math.h>
#include <string.h>
static constexpr size_t line_lengths[reverb_line_count] = {1423, 1877, 2237, 2591};
void reverb_reset(reverb_state *state) {
 if(state->history) *state->history = (typeof(*state->history)){};
}
void reverb_set(reverb_state *state, float mix, float decay, float damping) {
 if(state->mix == 0.0f && mix > 0.0f) reverb_reset(state);
 for(size_t line = 0; line < reverb_line_count; ++line) state->feedback[line] = powf(0.001f, (float)line_lengths[line] / ((float)pcm_rate * decay));
 state->mix = mix;
 state->decay = decay;
 state->damping = damping;
}
void apply_reverb(float *pcm, reverb_state *state) {
 if(state->mix == 0.0f) return;
 reverb_hist *history = state->history;
 const float damping = state->damping * 0.95f;
 for(size_t index = 0; index < mixed_samples; index += 2) {
  float delayed[reverb_line_count];
  size_t offset = 0;
  for(size_t line = 0; line < reverb_line_count; ++line) {
   delayed[line] = history->buffer[offset + history->position[line]];
   float filtered = delayed[line] + (history->filtered[line] - delayed[line]) * damping;
   history->filtered[line] = fabsf(filtered) < 1.0e-20f ? 0.0f : filtered;
   offset += line_lengths[line];
  }
  const float a = history->filtered[0] + history->filtered[1];
  const float b = history->filtered[0] - history->filtered[1];
  const float c = history->filtered[2] + history->filtered[3];
  const float d = history->filtered[2] - history->filtered[3];
  const float mixed[reverb_line_count] = {a + c, b + d, a - c, b - d};
  const float left = pcm[index];
  const float right = pcm[index + 1U];
  const float input[reverb_line_count] = {left, right, -left, -right};
  offset = 0;
  for(size_t line = 0; line < reverb_line_count; ++line) {
   const size_t position = history->position[line];
   history->buffer[offset + position] = 0.5f * (input[line] + mixed[line] * state->feedback[line]);
   history->position[line] = position + 1U == line_lengths[line] ? 0 : position + 1U;
   offset += line_lengths[line];
  }
  const float wet_left = 0.5f * (delayed[0] + delayed[1] - delayed[2] - delayed[3]);
  const float wet_right = 0.5f * (delayed[0] - delayed[1] + delayed[2] - delayed[3]);
  pcm[index] = left + (wet_left - left) * state->mix;
  pcm[index + 1U] = right + (wet_right - right) * state->mix;
 }
}
