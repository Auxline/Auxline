// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media.h"
typedef struct meter {
 struct tally {
  size_t count;
  double squares[2], envelope[2][envbins], first[2][meterbands], second[2][meterbands];
 } now;
 metersnap done;
 bool ready, on;
} meter;
void meterpush(meter *m, const float *pcm);
