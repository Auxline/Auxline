// SPDX-License-Identifier: Apache-2.0
#pragma once
enum { no_overlap = 120 };
void no_mdct_init(float *weights);
void no_mdct(const float *in, float *coeff, int active);
void no_imdct_overlap(const float *x, float *pcm, float *tail, int n);
