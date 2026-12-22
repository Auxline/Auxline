// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include <math.h>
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
typedef int mask4 [[gnu::vector_size(16)]];
void apply_reverb(float *pcm, reverb_state *state) {
 if(state->mix == 0.0f) return;
 reverb_hist *history = state->history;
 const float damping = state->damping * 0.95f;
 const float mix = state->mix;
 const f4 feedback = state->feedback;
 f4 filtered = history->filtered;
 float *cursors[reverb_line_count];
 float *ends[reverb_line_count];
 float *start = history->buffer;
 for(size_t line = 0; line < reverb_line_count; ++line) {
  cursors[line] = start + history->position[line];
  start += line_lengths[line];
  ends[line] = start;
 }
 for(size_t index = 0; index < mixed_samples; index += 2) {
  const f4 delayed = {*cursors[0], *cursors[1], *cursors[2], *cursors[3]};
  filtered = delayed + (filtered - delayed) * damping;
  const mask4 tiny = filtered < 1.0e-20f & -filtered < 1.0e-20f;
  filtered = (f4)(~tiny & (mask4)filtered);
  const f4 pairs = __builtin_shufflevector(filtered, filtered, 0, 0, 2, 2) + __builtin_shufflevector(filtered, -filtered, 1, 5, 3, 7);
  const f4 mixed = __builtin_shufflevector(pairs, pairs, 0, 1, 0, 1) + __builtin_shufflevector(pairs, -pairs, 2, 3, 6, 7);
  const float left = pcm[index];
  const float right = pcm[index + 1U];
  const f4 stored = 0.5f * ((f4){left, right, -left, -right} + mixed * feedback);
  for(size_t line = 0; line < reverb_line_count; ++line) {
   *cursors[line]++ = stored[line];
   if(cursors[line] == ends[line]) cursors[line] -= line_lengths[line];
  }
  const float wet_left = 0.5f * (delayed[0] + delayed[1] - delayed[2] - delayed[3]);
  const float wet_right = 0.5f * (delayed[0] - delayed[1] + delayed[2] - delayed[3]);
  pcm[index] = left + (wet_left - left) * mix;
  pcm[index + 1U] = right + (wet_right - right) * mix;
 }
 history->filtered = filtered;
 for(size_t line = 0; line < reverb_line_count; ++line) history->position[line] = (size_t)(cursors[line] + line_lengths[line] - ends[line]);
}
