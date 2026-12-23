// SPDX-License-Identifier: Apache-2.0
#include "effects.h"
#include <math.h>
#include <string.h>
#include <threads.h>
static float ka[eqbands];
static f8 kb[4], kg[4];
static void setband(size_t band, double center) {
 const double middle = cos(2 * M_PI * center / pcmrate), angle = 2 * M_PI * center / sqrt(pow(2, 2.0 / 3)) / pcmrate, edge = cos(angle), slope = sin(angle) * sin(angle);
 const double shared = 0.5 * middle * middle - edge * middle + 0.5, a = shared - slope, b = edge * edge + 0.5 * middle * middle - edge * middle - 0.5 + slope;
 const double vertex = -b / (2 * a), spread = sqrt(-(0.25 * a - b * b / (4 * a)) / a), root = fmin(vertex - spread, vertex + spread);
 ka[band] = (float)(2 - 4 * root);
 for(size_t lane = 2 * band % 8; lane < 2 * band % 8 + 2; ++lane) {
  kb[band / 4][lane] = (float)(2 * root);
  kg[band / 4][lane] = (float)(2 * (0.5 + root) * middle);
 }
}
static void prepare(void) {
 for(size_t band = 0; band < eqbands; ++band) setband(band, ((const double[]){25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000, 6300, 10000, 16000})[band]);
}
void eqreset(equalizer *e) {
 memset(e->in, 0, sizeof(e->in));
 memset(e->out, 0, sizeof(e->out));
}
void eqset(equalizer *e, const float gains[eqbands]) {
 static once_flag once = ONCE_FLAG_INIT;
 const bool was = e->on;
 call_once(&once, prepare);
 e->on = false;
 for(size_t i = 0; i < eqbands; ++i) {
  e->on |= gains[i] != 0;
  e->gains[2 * i] = e->gains[2 * i + 1] = gains[i] * ka[i];
 }
 if(was != e->on) eqreset(e);
}
void equalize(float *pcm, equalizer *e) {
 f8 gains[4], y1[4], y2[4];
 f2 x1, x2;
 memcpy(gains, e->gains, sizeof(gains));
 memcpy(y2, e->out[0], sizeof(y2));
 memcpy(y1, e->out[1], sizeof(y1));
 memcpy(&x2, e->in[0], sizeof(x2));
 memcpy(&x1, e->in[1], sizeof(x1));
 for(size_t i = 0; i < mixsamples; i += 8) {
  f8 sum[4] = {};
  for(size_t j = 0; j < 4; ++j) {
   f2 x;
   memcpy(&x, pcm + i + 2 * j, sizeof(x));
   const f2 delta = x - x2;
   const f8 wide = __builtin_shufflevector(delta, delta, 0, 1, 0, 1, 0, 1, 0, 1);
   for(size_t k = 0; k < 4; ++k) {
    const f8 y = kg[k] * y1[k] + (wide - kb[k] * y2[k]);
    y2[k] = y1[k];
    y1[k] = y;
    sum[j] += y * gains[k];
   }
   x2 = x1;
   x1 = x;
  }
  turn2(sum);
  const f8 all = load8(pcm + i) + (sum[0] + sum[1] + (sum[2] + sum[3]));
  for(size_t j = 0; j < 8; ++j) pcm[i + j] = clamp1(all[j]);
 }
 memcpy(e->out[0], y2, sizeof(y2));
 memcpy(e->out[1], y1, sizeof(y1));
 memcpy(e->in[0], &x2, sizeof(x2));
 memcpy(e->in[1], &x1, sizeof(x1));
}
