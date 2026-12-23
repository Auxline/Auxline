// SPDX-License-Identifier: Apache-2.0
#include "meter.h"
#include <math.h>
#include <string.h>
static constexpr size_t length = 9600;
typedef double d4 [[gnu::vector_size(32)]];
static const double coeffs[meterbands] = {1.999732275819124, 1.998929174952731, 1.995717846477207, 1.982889722747621, 1.931851652578137, 1.732050807568877, 1, 0};
static void close(meter *m) {
 const struct tally *t = &m->now;
 metersnap *d = &m->done;
 *d = (metersnap){};
 for(size_t ch = 0; ch < 2; ++ch) {
  d->rms[ch] = (float)sqrt(t->squares[ch] / length);
  for(size_t i = 0; i < envbins; ++i) {
   d->envelope[ch][i] = (float)t->envelope[ch][i];
   d->samplepeak[ch] = fmaxf(d->samplepeak[ch], d->envelope[ch][i]);
  }
  for(size_t i = 0; i < meterbands; ++i) {
   const double a = t->first[ch][i], b = t->second[ch][i];
   d->freqprobes[ch][i] = (float)(2 * sqrt(fmax(0, a * a + b * b - coeffs[i] * a * b)) / length);
  }
 }
 m->ready = true;
 m->now = (struct tally){};
}
void meterpush(meter *m, const float *pcm) {
 if(!m->on || m->ready) return;
 struct tally *t = &m->now;
 for(size_t ch = 0; ch < 2; ++ch) {
  d4 k[2], a[2], b[2];
  memcpy(k, coeffs, sizeof(k));
  memcpy(a, t->first[ch], sizeof(a));
  memcpy(b, t->second[ch], sizeof(b));
  double squares = t->squares[ch];
  for(size_t i = 0; i < framesamples; ++i) {
   const double x = (double)pcm[2 * i + ch];
   double *top = &t->envelope[ch][(t->count + i) / (length / envbins)];
   squares += x * x;
   if(fabs(x) > *top) *top = fabs(x);
   for(size_t half = 0; half < 2; ++half) {
    const d4 next = x + k[half] * a[half] - b[half];
    b[half] = a[half];
    a[half] = next;
   }
  }
  t->squares[ch] = squares;
  memcpy(t->first[ch], a, sizeof(a));
  memcpy(t->second[ch], b, sizeof(b));
 }
 t->count += framesamples;
 if(t->count == length) close(m);
}
