// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include <math.h>
static void lfo_gain(float *pcm, double phase, double half_depth, bool rotate) {
 const double sine = sin(phase);
 if(rotate) {
  pcm[0] *= (float)((sine + 1.0) * 0.5);
  pcm[1] *= (float)((1.0 - sine) * 0.5);
 } else {
  const float multiplier = (float)(1.0 - half_depth + half_depth * sine);
  pcm[0] *= multiplier;
  pcm[1] *= multiplier;
 }
}
static double lfo_frame(float *pcm, double phase, float frequency, double half_depth, bool rotate) {
 const double pi = 3.1415926535897932384626433832795;
 const double two_pi = 2.0 * pi;
 const double step = two_pi * (double)frequency / (double)pcm_rate;
 phase = remainder(phase, two_pi);
 if(step >= -pi && step <= pi) {
  for(size_t i = 0; i < mixed_samples; i += 2) {
   lfo_gain(pcm + i, phase, half_depth, rotate);
   phase += step;
   if(phase > pi) phase -= two_pi;
   else if(phase < -pi) {
    phase += two_pi;
    if(phase == 0.0) phase = -0.0;
   }
  }
 } else {
  for(size_t i = 0; i < mixed_samples; i += 2) {
   lfo_gain(pcm + i, phase, half_depth, rotate);
   phase = remainder(phase + step, two_pi);
  }
 }
 return phase;
}
void apply_rotation(float *pcm, rotation_state *state) {
 if(state->rotation_hz == 0.0f) return;
 state->phase = lfo_frame(pcm, state->phase, state->rotation_hz, 0.0, true);
}
void apply_tremolo(float *pcm, tremolo_state *state) {
 if(state->depth == 0.0f) return;
 state->phase = lfo_frame(pcm, state->phase, state->frequency, (double)state->depth * 0.5, false);
}
