// SPDX-License-Identifier: Apache-2.0
#include "mdct.h"
#include "dct.h"
#include <math.h>
static float win[nooverlap];
void mdctinit(float *weights) {
 dctinit();
 for(int j = 0; j < nooverlap; j++) {
  double f = sin(3.14159265358979323846 * (j + .5) / (2 * nooverlap));
  win[j] = (float)sin(1.57079632679489661923 * f * f);
  weights[j] = win[j] * win[j];
 }
}
void nomdct(const float *old, const float *in, float *coeff, int active) {
 enum { n = 480, laphalf = nooverlap / 2 };
 float x[n];
 const int half = n / 2, last = n - 1 - laphalf;
 for(int j = 0; j < laphalf; j++) {
  const float a = in[last + 1 + j] * win[laphalf - 1 - j];
  const float b = in[last - j] * win[laphalf + j];
  x[j] = -a - b;
 }
 for(int j = laphalf; j < half; j++) x[j] = -0.f - in[last - j];
 for(int j = half; j < n - laphalf; j++) x[j] = 0.f - in[last - j];
 for(int j = 0; j < laphalf; j++) {
  const int mirror = nooverlap - 1 - j;
  x[n - laphalf + j] = old[j] * win[j] - old[mirror] * win[mirror];
 }
 dctrun(x, coeff, n);
 const float scale = 65536.f / (float)n;
 for(int j = 0; j < active; j++) coeff[j] *= scale;
}
void unmdct(const float *x, float *pcm, float *tail, int n) {
 enum { half = nooverlap / 2 };
 for(int j = 0; j < half; j++) pcm[j] = x[n - half + j] * win[j] + tail[j];
 for(int j = half; j < nooverlap; j++) pcm[j] = (-x[n + half - 1 - j]) * win[j] + tail[j];
 for(int j = nooverlap; j < n; j++) pcm[j] = -x[n + half - 1 - j];
 for(int j = 0; j < half; j++) tail[j] = (-x[half - 1 - j]) * win[nooverlap - 1 - j];
 for(int j = half; j < nooverlap; j++) tail[j] = (-x[j - half]) * win[nooverlap - 1 - j];
}
