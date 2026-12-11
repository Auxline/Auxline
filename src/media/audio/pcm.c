// SPDX-License-Identifier: Apache-2.0
#include "pcm.h"
#include <math.h>
bool finite_pcm(const float *samples, size_t sample_count) {
 size_t index = 0;
 while(sample_count - index >= 32) {
  unsigned int invalid = 0;
  for(size_t lane = 0; lane < 32; ++lane) invalid |= (unsigned int)!isfinite(samples[index + lane]);
  if(invalid) return false;
  index += 32;
 }
 for(; index < sample_count; ++index) {
  if(!isfinite(samples[index])) return false;
 }
 return true;
}
