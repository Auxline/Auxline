// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include "lfo.h"
void apply_tremolo(float *pcm, tremolo_state *state) {
 if(state->depth == 0.0f) return;
 state->phase = lfo_frame(pcm, state->phase, state->frequency, (double)state->depth * 0.5, false);
}
