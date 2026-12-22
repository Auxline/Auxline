// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include <math.h>
#include <string.h>
static constexpr size_t seek = 384, piece = hop + overlap, half = overlap / 2, lags = seek / 2;
void stretchzero(stretcher *s) { *s = (stretcher){.step = s->step, .tempo = s->tempo, .at = 1}; }
size_t stretchneed(const stretcher *s) {
 const size_t used = (size_t)(s->skip + hop * s->tempo);
 return s->tempo == 1 ? 1 : used > piece + seek ? used : piece + seek;
}
static float *grow(stretcher *s, size_t count) {
 const size_t past = s->at - 1;
 memmove(s->out, s->out + past * 2, (s->ready - past) * 2 * sizeof(float));
 s->at = 1;
 s->ready += count - past;
 return s->out + (s->ready - count) * 2;
}
static float pair(const float *x) { return x[0] + x[1] + (x[2] + x[3]); }
static size_t bestoffset(const float *tail, const float *in) {
 float want[half], mono[half + lags], top = -INFINITY;
 double energy = 1e-9;
 size_t best = 0;
 for(size_t i = 0; i < half; ++i) want[i] = pair(tail + i * 4);
 for(size_t i = 0; i < half + lags; ++i) mono[i] = pair(in + i * 4);
 for(size_t i = 0; i < half; ++i) energy += (double)(mono[i] * mono[i]);
 for(size_t at = 0; at < lags; at += 64) {
  f8 match[8] = {};
  for(size_t i = 0; i < half; ++i)
   for(size_t v = 0; v < 8; ++v) match[v] += load8(mono + at + i + v * 8) * want[i];
  for(size_t lane = 0; lane < 64; ++lane) {
   const float *x = mono + at + lane, m = match[lane / 8][lane % 8], score = m * fabsf(m) / (float)energy;
   if(score > top) {
    top = score;
    best = at + lane;
   }
   energy += (double)(x[half] * x[half]) - (double)(*x * *x);
  }
 }
 return best * 2;
}
size_t stretchfeed(stretcher *s, const float *in, size_t have, bool last) {
 if(!s->ready) {
  memcpy(s->out, in, sizeof(f2));
  s->ready = 1;
 }
 if(s->tempo == 1 || last) {
  if(!s->tailed) {
   const size_t count = have < hop ? have : hop;
   memcpy(grow(s, count), in, count * 2 * sizeof(float));
   return count;
  }
  memcpy(grow(s, overlap), s->tail, sizeof(s->tail));
  s->tailed = false;
  return s->keep;
 }
 const double skip = s->skip + hop * s->tempo;
 const size_t used = (size_t)skip, offset = s->tailed ? bestoffset(s->tail, in) : 0, end = offset + piece;
 float *out = grow(s, hop);
 in += offset * 2;
 memcpy(out, in, hop * 2 * sizeof(float));
 for(size_t i = 0; s->tailed && i < overlap * 2; ++i) {
  const float weight = (float)(i / 2) / overlap;
  out[i] = s->tail[i] * (1 - weight) + in[i] * weight;
 }
 memcpy(s->tail, in + hop * 2, sizeof(s->tail));
 s->tailed = true;
 s->keep = end > used ? end - used : 0;
 s->skip = skip - (double)used;
 return used;
}
size_t stretchpull(stretcher *s, float *to, size_t count) {
 typedef double d4 [[gnu::vector_size(32)]];
 typedef int i4 [[gnu::vector_size(16)]];
 const float *in = s->out + (s->at - 1) * 2;
 d4 spots = s->phase + s->step * (d4){0, 1, 2, 3};
 size_t n = 0;
 for(; n < count; n += 4, spots += 4 * s->step) {
  const i4 from = __builtin_convertvector(spots, i4);
  if(s->at + (size_t)from[3] + 2 >= s->ready) break;
  const f4 part = __builtin_convertvector(spots - __builtin_convertvector(from, d4), f4);
  const f8 t = __builtin_shufflevector(part, part, 0, 0, 1, 1, 2, 2, 3, 3);
  f8 w[4];
  for(size_t i = 0; i < 4; ++i) w[i] = load8(in + from[i] * 2);
  turn2(w);
  const f8 a = 1.5f * (w[1] - w[2]) + 0.5f * (w[3] - w[0]), b = w[0] - 2.5f * w[1] + 2.0f * w[2] - 0.5f * w[3], c = 0.5f * (w[2] - w[0]);
  store8(to + n * 2, ((a * t + b) * t + c) * t + w[1]);
 }
 const int past = (int)spots[0];
 s->at += (size_t)past;
 s->phase = spots[0] - past;
 return n;
}
