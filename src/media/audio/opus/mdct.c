// SPDX-License-Identifier: Apache-2.0
#include "mdct.h"
#include "dct.h"
#include <math.h>
static float win[no_overlap];
void no_mdct_init(float *weights) {
 dct_init();
 for(int j = 0; j < no_overlap; j++) {
  double f = sin(3.14159265358979323846 * (j + .5) / (2 * no_overlap));
  win[j] = (float)sin(1.57079632679489661923 * f * f);
  weights[j] = win[j] * win[j];
 }
}
void no_mdct(const float *in, float *coeff, int active) {
 enum { n = 480, overlap_half = no_overlap / 2 };
 float x[n];
 const int half = n / 2;
 for(int j = 0; j < overlap_half; j++) {
  const float a = in[n + overlap_half + j] * win[overlap_half - 1 - j];
  const float b = in[n + overlap_half - 1 - j] * win[overlap_half + j];
  x[j] = -a - b;
 }
 for(int j = overlap_half; j < half; j++) x[j] = -0.f - in[n + overlap_half - 1 - j];
 for(int j = half; j < n - overlap_half; j++) x[j] = 0.f - in[n + overlap_half - 1 - j];
 for(int j = 0; j < overlap_half; j++) {
  const int mirror = no_overlap - 1 - j;
  x[n - overlap_half + j] = in[j] * win[j] - in[mirror] * win[mirror];
 }
 dct_run(x, coeff, n);
 float scale = 2.f / (float)n;
 for(int j = 0; j < active; j++) coeff[j] = (coeff[j] * scale) * 32768.f;
}
void no_imdct_overlap(const float *x, float *pcm, float *tail, int n) {
 enum { half = no_overlap / 2 };
 for(int j = 0; j < half; j++) pcm[j] = x[n - half + j] * win[j] + tail[j];
 for(int j = half; j < no_overlap; j++) pcm[j] = (-x[n + half - 1 - j]) * win[j] + tail[j];
 for(int j = no_overlap; j < n; j++) pcm[j] = -x[n + half - 1 - j];
 for(int j = 0; j < half; j++) tail[j] = (-x[half - 1 - j]) * win[no_overlap - 1 - j];
 for(int j = half; j < no_overlap; j++) tail[j] = (-x[j - half]) * win[no_overlap - 1 - j];
}
