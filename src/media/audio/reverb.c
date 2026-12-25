// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include <math.h>
static constexpr size_t lengths[verblines] = {1423, 1877, 2237, 2591};
void reverbset(reverb *r, const fxreverb *to) {
 if(r->mix == 0) *r->tape = (tape){};
 for(size_t i = 0; i < verblines; ++i) r->feedback[i] = exp2f(-9.9657843f * (float)lengths[i] / ((float)pcmrate * to->decay));
 r->mix = to->mix;
 r->damping = to->damping * 0.95f;
}
void reverberate(float *pcm, reverb *r) {
 tape *t = r->tape;
 const f4 feedback = r->feedback;
 const float wet = r->mix, damping = r->damping;
 f4 filtered = t->filtered;
 float *at[verblines], *ends[verblines], *start = t->samples;
 for(size_t i = 0; i < verblines; ++i) {
  at[i] = start + t->at[i];
  start += lengths[i];
  ends[i] = start;
 }
 for(size_t i = 0; i < mixsamples; i += 2) {
  const f4 late = {*at[0], *at[1], *at[2], *at[3]};
  filtered = late + (filtered - late) * damping;
  const f4 pairs = __builtin_shufflevector(filtered, filtered, 0, 0, 2, 2) + __builtin_shufflevector(filtered, -filtered, 1, 5, 3, 7);
  const f4 mixed = __builtin_shufflevector(pairs, pairs, 0, 1, 0, 1) + __builtin_shufflevector(pairs, -pairs, 2, 3, 6, 7);
  const float left = pcm[i], right = pcm[i + 1];
  const f4 stored = 0.5f * ((f4){left, right, -left, -right} + mixed * feedback);
  for(size_t line = 0; line < verblines; ++line) {
   *at[line]++ = stored[line];
   if(at[line] == ends[line]) at[line] -= lengths[line];
  }
  pcm[i] = left + (0.5f * (late[0] + late[1] - late[2] - late[3]) - left) * wet;
  pcm[i + 1] = right + (0.5f * (late[0] - late[1] + late[2] - late[3]) - right) * wet;
 }
 t->filtered = filtered;
 for(size_t i = 0; i < verblines; ++i) t->at[i] = (size_t)(at[i] + lengths[i] - ends[i]);
}
