// SPDX-License-Identifier: Apache-2.0
#include "resampler.h"
#include "vec.h"
#include <stdlib.h>
#include <threads.h>
struct resamp {
 unsigned rate, step, phases;
 resamp *next;
 alignas(64) float weights[][taps];
};
static void fill(resamp *r) {
 const double cutoff = 0.94 * fmin(1, (double)pcmrate / r->rate);
 for(unsigned phase = 0; phase < r->phases; ++phase) {
  double sum = 0;
  float weights[taps];
  for(int tap = 0; tap < taps; ++tap) {
   const double distance = tap - radius + 1 - (double)phase / r->phases, angle = M_PI * distance;
   const double window = 0.42 + 0.5 * cos(angle / radius) + 0.08 * cos(2 * angle / radius);
   const double weight = window * (fabs(distance) < 1e-12 ? cutoff : sin(angle * cutoff) / angle);
   weights[tap] = (float)weight;
   sum += weight;
  }
  for(int tap = 0; tap < taps; ++tap) r->weights[phase][(tap & ~6) | (tap & 2) << 1 | (tap & 4) >> 1] = (float)((double)weights[tap] / sum);
 }
}
const resamp *resamplerat(unsigned rate) {
 static mtx_t lock;
 static resamp *tables;
 mtx_lock(&lock);
 resamp *r = tables;
 while(r && r->rate != rate) r = r->next;
 if(!r) {
  unsigned a = pcmrate, b = rate;
  while(b) {
   const unsigned rest = a % b;
   a = b;
   b = rest;
  }
  r = aligned_alloc(64, sizeof(*r) + pcmrate / a * sizeof(*r->weights));
  if(r) {
   *r = (resamp){.rate = rate, .step = rate / a, .phases = pcmrate / a, .next = tables};
   fill(r);
   tables = r;
  }
 }
 mtx_unlock(&lock);
 return r;
}
[[gnu::always_inline]] static inline void render(const float *const in[4], const float *const weights[4], unsigned channels, float *out) {
 f8 sums[4] = {};
 for(unsigned tap = 0; tap < taps; tap += 8)
  for(unsigned i = 0; i < 4; ++i) {
   const f8 w = load8(weights[i] + tap), first = load8(in[i] + channels * tap);
   const f8 low = channels == 2 ? first : __builtin_shufflevector(first, first, 0, 0, 1, 1, 2, 2, 3, 3);
   const f8 high = channels == 2 ? load8(in[i] + 2 * tap + 8) : __builtin_shufflevector(first, first, 4, 4, 5, 5, 6, 6, 7, 7);
   sums[i] += low * __builtin_shufflevector(w, w, 0, 0, 1, 1, 4, 4, 5, 5);
   sums[i] += high * __builtin_shufflevector(w, w, 2, 2, 3, 3, 6, 6, 7, 7);
  }
 turn2(sums);
 const f8 all = sums[0] + sums[1] + (sums[2] + sums[3]);
 if(channels == 2) store8(out, all);
 else
  for(unsigned i = 0; i < 4; ++i) out[i] = all[2 * i];
}
void resample(const resamp *r, const float *in, uint64_t first, uint64_t length, unsigned channels, uint64_t position, unsigned count, float *out) {
 const unsigned hop = r->step / r->phases, turn = r->step % r->phases;
 int64_t start = (int64_t)(position * r->step / r->phases) - radius + 1;
 unsigned phase = (unsigned)(position * r->step % r->phases);
 for(unsigned i = 0; i < count; i += 4, out += 4 * channels) {
  const float *from[4], *weights[4];
  float edge[4][taps * 2];
  int64_t starts[4];
  for(unsigned lane = 0; lane < 4; ++lane) {
   starts[lane] = start;
   weights[lane] = r->weights[phase];
   phase += turn;
   start += hop + (phase >= r->phases);
   phase -= phase >= r->phases ? r->phases : 0;
  }
  const bool inside = starts[0] >= 0 && (uint64_t)starts[3] + taps <= length;
  for(unsigned lane = 0; lane < 4; ++lane) {
   from[lane] = inside ? in + ((uint64_t)starts[lane] - first) * channels : edge[lane];
   for(int tap = 0; !inside && tap < taps; ++tap) {
    const int64_t last = (int64_t)length - 1, at = starts[lane] + tap, spot = at < 0 ? 0 : at > last ? last : at;
    for(unsigned ch = 0; ch < channels; ++ch) edge[lane][(unsigned)tap * channels + ch] = in[(uint64_t)(spot - (int64_t)first) * channels + ch];
   }
  }
  if(channels == 2) render(from, weights, 2, out);
  else render(from, weights, 1, out);
 }
}
