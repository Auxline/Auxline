// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
typedef struct low_pass_state {
 float smoothing;
 float value[2];
 bool initialized;
} low_pass_state;
void lowpass_state_reset(low_pass_state *state);
void apply_lowpass(float *pcm, low_pass_state *state);
