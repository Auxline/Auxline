// SPDX-License-Identifier: Apache-2.0
#include "resampler.h"
#include "vec.h"
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static constexpr uint32_t rows = pcmrate / 4;
struct resamp {
 unsigned rate, cycle, edge;
 resamp *next;
 alignas(32) float weights[][4][taps + 8];
};
static void fill(resamp *r) {
 const double cutoff = r->edge ? 1.09 : 0.94 * fmin(1, (double)pcmrate / r->rate), reach = radius - r->edge;
 for(unsigned i = 0; i < 4 * r->cycle; ++i) {
  const uint64_t at = (uint64_t)i * r->rate, base = (uint64_t)(i / 4) * r->rate / rows;
  float weights[taps] = {};
  double sum = 0;
  for(unsigned tap = r->edge; tap < taps - r->edge; ++tap) {
   const double distance = (int)tap - radius + 1 - (double)(at % pcmrate) / pcmrate, angle = M_PI * distance;
   const double window = 0.42 + 0.5 * cos(angle / reach) + 0.08 * cos(2 * angle / reach);
   const double weight = window * (fabs(distance) < 1e-12 ? cutoff : sin(angle * cutoff) / angle);
   weights[tap] = (float)weight;
   sum += weight;
  }
  for(int tap = 0; tap < taps; ++tap) r->weights[i / 4][i % 4][at / pcmrate - base + (unsigned)tap] = (float)((double)weights[tap] / sum);
 }
}
const resamp *resampat(unsigned rate) {
 static mtx_t lock;
 static resamp *tables;
 mtx_lock(&lock);
 resamp *r = tables;
 while(r && r->rate != rate) r = r->next;
 if(!r) {
  unsigned a = rows, b = rate;
  while(b) {
   const unsigned rest = a % b;
   a = b;
   b = rest;
  }
  const size_t size = sizeof(*r) + rows / a * sizeof(*r->weights);
  r = calloc(1, size);
  *r = (resamp){.rate = rate, .cycle = rows / a, .edge = rate == 44100 ? 16 : 0, .next = tables};
  fill(r);
  tables = r;
 }
 mtx_unlock(&lock);
 return r;
}
static f8 half(f8 a, f8 b) { return __builtin_shufflevector(a, b, 0, 2, 8, 10, 4, 6, 12, 14) + __builtin_shufflevector(a, b, 1, 3, 9, 11, 5, 7, 13, 15); }
void resample(const resamp *r, const float *in, uint64_t have, unsigned channels, uint64_t position, unsigned count, float *out) {
 alignas(32) float side[2][2 * framelen + 3 * taps];
 const uint64_t start = position * r->rate / pcmrate, lead = start < radius - 1 ? radius - 1 - start : 0;
 for(unsigned ch = 0; ch < 2; ++ch) {
  const float *from = in + ch * (channels - 1);
  for(size_t i = 0; i < radius; i += 8) store8(side[ch] + i, *from - (f8){});
  for(size_t i = 0; i < have; i += 8) {
   const f8 x = load8(from + channels * i), y = load8(from + channels * i + 7 * (channels - 1));
   store8(side[ch] + lead + i, channels == 1 ? x : __builtin_shufflevector(x, y, 0, 2, 4, 6, 9, 11, 13, 15));
  }
  for(size_t i = 0; i < taps + 16; i += 8) store8(side[ch] + lead + have + i, from[channels * (have - 1)] - (f8){});
 }
 uint64_t row = position / 4;
 for(unsigned i = 0, at = (unsigned)(row % r->cycle); i < count; i += 4, ++row, out += 4 * channels) {
  const float *from = side[0] + (row * r->rate / rows - start), (*weights)[taps + 8] = r->weights[at];
  f8 left[4] = {}, right[4] = {};
  for(size_t tap = r->edge; tap < taps + 8 - r->edge; tap += 8) {
   const f8 x = load8(from + tap), y = load8(from + _Countof(side[0]) + tap);
   for(unsigned lane = 0; lane < 4; ++lane) {
    const f8 w = load8(weights[lane] + tap);
    left[lane] += x * w;
    right[lane] += y * w;
   }
  }
  const f8 a = half(half(left[0], right[0]), half(left[1], right[1])), b = half(half(left[2], right[2]), half(left[3], right[3]));
  const f8 all = __builtin_shufflevector(a, b, 0, 1, 2, 3, 8, 9, 10, 11) + __builtin_shufflevector(a, b, 4, 5, 6, 7, 12, 13, 14, 15);
  if(channels == 2) store8(out, all);
  else
   for(unsigned lane = 0; lane < 4; ++lane) out[lane] = all[2 * lane];
  if(++at == r->cycle) at = 0;
 }
}
