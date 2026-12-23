// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include <math.h>
#include <string.h>
static const double turn = 2 * M_PI;
typedef struct wave { double sin, cos, dsin, dcos; } wave;
static wave spin(double phase, double step) { return (wave){sin(phase), cos(phase), sin(step), cos(step)}; }
static double next(wave *w) {
 const double now = w->sin;
 w->sin = now * w->dcos + w->cos * w->dsin;
 w->cos = w->cos * w->dcos - now * w->dsin;
 return now;
}
void rotate(float *pcm, lfo *l) {
 const double step = remainder(turn * (double)l->hz / pcmrate, turn);
 if(step == 0) return;
 wave w = spin(l->phase, step);
 for(size_t i = 0; i < mixsamples; i += 2) {
  const double x = next(&w);
  pcm[i] *= (float)((x + 1) * 0.5);
  pcm[i + 1] *= (float)((1 - x) * 0.5);
 }
 l->phase = remainder(l->phase + step * framesamples, turn);
}
void tremolo(float *pcm, lfo *l) {
 const double step = remainder(turn * (double)l->hz / pcmrate, turn), half = (double)l->depth * 0.5;
 if(half == 0) return;
 wave w = spin(l->phase, step);
 for(size_t i = 0; i < mixsamples; i += 2) {
  const float gain = (float)(1 - half + half * next(&w));
  pcm[i] *= gain;
  pcm[i + 1] *= gain;
 }
 l->phase = remainder(l->phase + step * framesamples, turn);
}
void distort(float *pcm, const fxdistort *d) {
 for(size_t i = 0; i < mixsamples; ++i) {
  const float x = pcm[i], s = d->sinoffset + sinf(x * d->sinscale), c = d->cosoffset + cosf(x * d->cosscale);
  const float t = d->tanoffset + tanf(x * d->tanscale);
  pcm[i] = clamp1(d->offset + d->scale * s * c * t);
 }
}
void vibrate(float *pcm, vibrato *v) {
 const double step = turn * (double)v->hz / pcmrate;
 const float depth = v->depth;
 wave w = spin(v->phase, step);
 uint32_t at = v->at;
 for(size_t i = 0; i < mixsamples; i += 2) {
  const float delay = (float)((next(&w) + 1) * 0.5) * depth * (vibsize / 2) + 3;
  float back = (float)at - 1 - delay;
  if(back < 0) back += vibsize;
  if(back >= vibsize) back -= vibsize;
  const uint32_t from = (uint32_t)back;
  const float t = back - (float)from;
  const f2 *y = v->ring + from, a = 0.5f * (y[3] - y[0]) + 1.5f * (y[1] - y[2]), b = (y[0] - 2.5f * y[1]) + (2.0f * y[2] - 0.5f * y[3]), c = 0.5f * (y[2] - y[0]);
  const f2 out = ((a * t + b) * t + c) * t + y[1];
  memcpy(v->ring + at, pcm + i, sizeof(f2));
  if(at < 3) v->ring[vibsize + at] = v->ring[at];
  if(++at == vibsize) at = 0;
  memcpy(pcm + i, &out, sizeof(out));
 }
 v->phase = remainder(v->phase + step * framesamples, turn);
 v->at = at;
}
void smooth(float *pcm, lowpass *l) {
 const float k = 1 / l->smoothing;
 f2 last = l->last, x;
 if(!l->warm) memcpy(&last, pcm, sizeof(last));
 for(size_t i = 0; i < mixsamples; i += 2) {
  memcpy(&x, pcm + i, sizeof(x));
  last += (x - last) * k;
  memcpy(pcm + i, &last, sizeof(last));
 }
 l->last = last;
 l->warm = true;
}
void mix(float *pcm, const stereomix *m) {
 for(size_t i = 0; i < mixsamples; i += 2) {
  const double l = (double)pcm[i], r = (double)pcm[i + 1];
  pcm[i] = clamp1((float)(l * (double)m->ll + r * (double)m->rl));
  pcm[i + 1] = clamp1((float)(l * (double)m->lr + r * (double)m->rr));
 }
}
