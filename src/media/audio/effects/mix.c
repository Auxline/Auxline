// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include "../pcm.h"
void mix_stereo(float *pcm, const stereomix *mix) {
 const double left_to_left = (double)mix->left_to_left, left_to_right = (double)mix->left_to_right;
 const double right_to_left = (double)mix->right_to_left, right_to_right = (double)mix->right_to_right;
 for(size_t index = 0; index < mixed_samples; index += 2) {
  const double left = (double)pcm[index];
  const double right = (double)pcm[index + 1];
  pcm[index] = pcm_clamp_unit((float)(left * left_to_left + right * right_to_left));
  pcm[index + 1] = pcm_clamp_unit((float)(left * left_to_right + right * right_to_right));
 }
}
