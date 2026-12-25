// SPDX-License-Identifier: Apache-2.0
#pragma once
enum { nooverlap = 120 };
void mdctinit(float *weights);
void nomdct(const float *old, const float *in, float *coeff, int active);
void unmdct(const float *x, float *pcm, float *tail, int n);
