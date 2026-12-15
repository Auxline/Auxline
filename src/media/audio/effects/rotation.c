// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include "lfo.h"
void apply_rotation(float *pcm, rotation_state *state) {
 if(state->rotation_hz == 0.0f) return;
 state->phase = lfo_frame(pcm, state->phase, state->rotation_hz, 0.0, true);
}
