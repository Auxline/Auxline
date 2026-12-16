// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include "../pcm.h"
void mix_stereo(const float *input, float *output, const stereomix *mix) {
 for(size_t pair = 0; pair < framesamples; ++pair) {
  const size_t index = pair * 2;
  const double left = (double)input[index];
  const double right = (double)input[index + 1];
  output[index] = pcm_clamp_unit((float)(left * (double)mix->left_to_left + right * (double)mix->right_to_left));
  output[index + 1] = pcm_clamp_unit((float)(left * (double)mix->left_to_right + right * (double)mix->right_to_right));
 }
}
