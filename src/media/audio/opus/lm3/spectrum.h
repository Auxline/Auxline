// SPDX-License-Identifier: Apache-2.0
#include "pulse-cache.h"
enum { plen = 176 };
static uint32_t u_data[2160];
static uint16_t u_offset[plen + 1];
static uint32_t *urow(int n) { return u_data + u_offset[n]; }
struct rot { float c, s; };
static struct rot rot[3][109];
static uint8_t cache_map[sizeof cache_bits50], pulse_q[23][257];
static void init_pulse_q(void) {
 unsigned rows = 0;
 for(size_t j = 0; j < sizeof cache_bits50;) {
  const uint8_t *cache = cache_bits50 + j;
  int hi = 1;
  for(int bits = 0; bits <= 256; bits++) {
   const int b = bits - 1;
   while(hi < cache[0] && cache[hi] < b) hi++;
   int lo = hi - 1;
   pulse_q[rows][bits] = (uint8_t)(b - (lo ? cache[lo] : -1) <= cache[hi] - b ? lo : hi);
  }
  cache_map[j] = (uint8_t)rows++;
  j += (size_t)cache[0] + 1;
 }
}
static void init_pulses(void) {
 uint8_t limits[plen + 1] = {};
 unsigned used = 0;
 memset(cache_map, 0, sizeof cache_map);
 init_pulse_q();
 for(int h = 0; h <= 4; h++)
  for(int j = 0; j < m; j++) {
   int offset = cache_index50[h * m + j];
   if(offset < 0 || cache_map[offset + 1]) continue;
   int n = (c_width(j) << h) >> 1;
   limits[n] = (uint8_t)max(limits[n], pulses(cache_bits50[offset]));
   for(int q = 1; q <= cache_bits50[offset]; q++) {
    int k = pulses(q);
    if(2 * k >= n) break;
    cache_map[offset + q] = (uint8_t)++used;
    for(int i = 0; i < 3; i++) {
     float g = (float)n / (float)(n + (15 - 5 * i) * k), t = .7853981633974483096f * g * g;
     rot[i][used] = (struct rot){cosf(t), sinf(t)};
    }
   }
  }
 unsigned width = 2, cells = 0;
 for(int n = plen; n >= 0; n--) {
  width = (unsigned)max((int)width, limits[n] + 2);
  limits[n] = (uint8_t)width;
  u_offset[n] = (uint16_t)cells;
  cells += width;
 }
 urow(0)[0] = 1;
 for(int w = 1; w <= plen; w++) {
  uint32_t *row = urow(w), *prev = urow(w - 1);
  for(int k = 1; k < limits[w]; k++) {
   uint64_t sum = (uint64_t)prev[k] + prev[k - 1] + row[k - 1];
   row[k] = sum > UINT32_MAX ? UINT32_MAX : (uint32_t)sum;
  }
 }
}
static int mulq(int a, int b) { return (16384 + a * b) >> 15; }
static int cosq(int a) {
 int y = (4096 + a * a) >> 13;
 return 32768 - y + mulq(y, -7651 + mulq(y, 8277 + mulq(-626, y)));
}
static int logtan(int a, int b) {
 int x = bits((uint32_t)a), y = bits((uint32_t)b);
 a <<= 15 - x;
 b <<= 15 - y;
 return (x - y) * 2048 + mulq(a, 7932 + mulq(a, -2597)) - mulq(b, 7932 + mulq(b, -2597));
}
struct spec {
 struct coder *r;
 uint32_t *seed;
 int room, logn, band, tf, spread, lm;
};
static int angle_levels(int b, int top, int den, int off) {
 static const int exp2_8[8] = {16384, 17866, 19483, 21247, 23170, 25267, 27554, 30048};
 int q = min(64, min((b + den * off) / den, b - top - 32));
 return q < 4 ? 1 : (((exp2_8[q & 7] >> (14 - (q >> 3))) + 1) & ~1);
}
static int angle_delta(int n, int a) { return a == 0 ? -16384 : a == 16384 ? 16384 : mulq((n - 1) << 7, logtan(cosq(16384 - a), cosq(a))); }
static int pulse_index(const uint8_t *cache, int b, int room) {
 int q = pulse_q[cache_map[cache - cache_bits50]][min(256, max(0, b))];
 while(q > 0 && cache[q] + 1 > room) q--;
 return q;
}
[[gnu::always_inline]] static inline int angle(struct spec *s, int n, int *b, int lm, int blocks, int stereo, int intensity, int *delta, int *inversion) {
 struct coder *r = s->r;
 int t = tellq(r), top = s->logn + lm * 8, n2 = 2 * n - 1 - (stereo && n == 2), off = top / 2 - (stereo && n == 2 ? 16 : 4);
 int levels = stereo && intensity ? 1 : angle_levels(*b, top, n2, off);
 int x = 0;
 if(levels == 1) {
  if(stereo && *b > 16 && s->room > 16) *inversion = read_bit(r, 2);
 } else if(stereo && n > 2) {
  int h = levels / 2, m = 3 * (h + 1), total = m + h;
  int v = (int)slot(r, (unsigned)total);
  bool lower = v < m;
  x = lower ? v / 3 : h + 1 + v - m;
  int low = lower ? 3 * x : v;
  advance(r, (uint32_t)low, (uint32_t)(low + (lower ? 3 : 1)), (uint32_t)total);
 } else if(stereo || blocks > 1) x = (int)read_integer(r, (unsigned)levels + 1);
 else {
  int h = levels / 2 + 1, total = h * h, v = (int)slot(r, (unsigned)total);
  int upper = v >= h * (h + 1) / 2;
  int y = upper ? total - 1 - v : v;
  int a = (int)((sqrtf((float)(8 * y + 1)) - 1.f) * .5f);
  int low = a * (a + 1) / 2;
  x = upper ? levels - a : a;
  if(upper) low = total - low - a - 1;
  advance(r, (uint32_t)low, (uint32_t)(low + a + 1), (uint32_t)total);
 }
 int used = tellq(r) - t;
 *b -= used;
 s->room -= used;
 int a = x * 16384 / levels;
 *delta = angle_delta(n, a);
 return a;
}
static uint32_t randstep(uint32_t *seed) { return *seed = 1664525u * (*seed) + 1013904223u; }
static void normalize(float *x, int n, float gain) {
 float e = 1e-15f;
 for(int i = 0; i < n; i++) e += x[i] * x[i];
 float m = gain / sqrtf(e);
 for(int i = 0; i < n; i++) x[i] *= m;
}
static void rotate_pass(float *x, int n, int step, float c, float s) {
 for(int pass = 0; pass < 2; pass++) {
  int i = pass ? n - 2 * step - 1 : 0, end = pass ? -1 : n - step, dir = pass ? -1 : 1;
  if(i < 0) continue;
  for(; i != end; i += dir) {
   float a = x[i], b = x[i + step];
   x[i] = a * c - b * s;
   x[i + step] = b * c + a * s;
  }
 }
}
static void rotate_one(float *x, int n, float c, float s) {
 if(n < 2) return;
 float a = x[0];
 for(int i = 0; i < n - 1; i++) {
  float b = x[i + 1];
  x[i] = a * c - b * s;
  a = b * c + a * s;
 }
 x[n - 1] = a;
 float b = x[n - 2];
 for(int i = n - 3; i >= 0; i--) {
  a = x[i];
  x[i + 1] = b * c + a * s;
  b = a * c - b * s;
 }
 x[0] = b;
}
static void rotate(float *x, int n, int b, int k, int spread, int offset) {
 if(2 * k >= n || !spread) return;
 offset = cache_map[offset];
 float c = rot[spread - 1][offset].c, s = rot[spread - 1][offset].s;
 int d = 0;
 if(n >= 8 * b) {
  d = 1;
  while((d * d + d) * b + (b >> 2) < n) d++;
 }
 n /= b;
 for(int i = 0; i < b; i++, x += n) {
  if(d) rotate_pass(x, n, d, s, c);
  rotate_one(x, n, c, s);
 }
}
static unsigned unit_pulse(float *x, int n, uint32_t code, float gain) {
 const bool neg = code >= (unsigned)n;
 unsigned pos = neg ? 2 * (unsigned)n - 1 - code : code;
 x[pos] = neg ? -gain : gain;
 return pos;
}
static unsigned shape(float *x, int n, int k, uint32_t v) {
 unsigned energy = 0;
 const uint16_t *rows = u_offset + n;
 for(; n > 2 && k > 2; n--, x++, rows--) {
  const uint32_t *row = u_data + *rows;
  uint32_t top = row[k + 1], zero = row[k];
  if(v >= zero && v < top) {
   *x = 0;
   v -= zero;
   continue;
  }
  int neg = v >= top;
  if(neg) v -= top;
  if(v >= row[k - 1]) {
   v -= row[--k];
   *x = neg ? -1.f : 1.f;
   ++energy;
   continue;
  }
  const uint32_t *first = row;
  for(unsigned len = (unsigned)(k - 1); len > 1;) {
   unsigned half = len >> 1;
   first += first[half] <= v ? half : 0;
   len -= half;
  }
  int a = (int)(first - row);
  int y = k - a;
  energy += (unsigned)(y * y);
  v -= row[a];
  *x = (float)(neg ? -y : y);
  k = a;
 }
 if(n == 1) {
  *x = (float)(v ? -k : k);
  return energy + (unsigned)(k * k);
 }
 if(n == 2 && k) {
  unsigned middle = 2 * (unsigned)k - 1;
  if(v == middle || v == middle + 1) {
   x[0] = 0;
   x[1] = (float)(v == middle ? k : -k);
   return energy + (unsigned)(k * k);
  }
  bool neg = v > middle + 1;
  if(neg) v -= middle + 2;
  int a = (int)((v + 1) >> 1), y = k - a;
  x[0] = (float)(neg ? -y : y);
  x[1] = (float)(v & 1 ? a : -a);
  return energy + (unsigned)(a * a + y * y);
 }
 memset(x, 0, (size_t)n * sizeof *x);
 if(k <= 1) {
  if(k) unit_pulse(x, n, v, 1.f);
  return energy + (unsigned)k;
 }
 unsigned square = (unsigned)n * (unsigned)n;
 int neg = v >= square;
 unsigned q = neg ? v - square : square - v - 1;
 unsigned m = (unsigned)sqrtf((float)q) + 1;
 unsigned d = (unsigned)n - m, r = v - (square - m * m);
 if(neg) r -= 2 * m * (m - 1) + 1;
 if(!r) {
  x[d] = neg ? -2.f : 2.f;
  return energy + 4;
 }
 x[d] = neg ? -1.f : 1.f;
 unsigned z = r - 1;
 if(z < m - 1) x[d + 1 + z] = 1.f;
 else x[d + 2 * m - 2 - z] = -1.f;
 return energy + 2;
}
static unsigned part(struct spec *s, float *x, const float *fold, int n, int b, int blocks, int lm, float g, unsigned fill) {
 const uint8_t *cache = cache_bits50 + cache_index50[(lm + 1) * m + s->band];
 if(lm != -1 && n > 2 && b > cache[cache[0]] + 12) {
  int inv = 0, d, a = angle(s, n / 2, &b, lm - 1, blocks, 0, 0, &d, &inv);
  if(blocks > 1 && (a & 16383)) {
   if(a > 8192) d -= d >> (5 - lm);
   else d = min(0, d + ((n / 2) * 8 >> (6 - lm)));
  }
  int m = max(0, min(b, (b - d) / 2)), side = b - m, prev = s->room, half = n / 2, b0 = blocks;
  if(blocks == 1) fill |= fill << 1;
  blocks = (blocks + 1) / 2;
  if(!a) fill &= (1u << blocks) - 1;
  else if(a == 16384) fill &= ((1u << blocks) - 1) << blocks;
  float g0 = g * (float)(a == 0 ? 32767 : a == 16384 ? 0 : cosq(a)) / 32768.f;
  float g1 = g * (float)(a == 16384 ? 32767 : a == 0 ? 0 : cosq(16384 - a)) / 32768.f;
  const float *f1 = fold ? fold + half : nullptr;
  unsigned c0, c1;
  if(m >= side) {
   c0 = part(s, x, fold, half, m, blocks, lm - 1, g0, fill);
   int rebate = m - (prev - s->room) - 24;
   c1 = part(s, x + half, f1, half, side + (a && rebate > 0 ? rebate : 0), blocks, lm - 1, g1, fill >> blocks);
  } else {
   c1 = part(s, x + half, f1, half, side, blocks, lm - 1, g1, fill >> blocks);
   int rebate = side - (prev - s->room) - 24;
   c0 = part(s, x, fold, half, m + (a != 16384 && rebate > 0 ? rebate : 0), blocks, lm - 1, g0, fill);
  }
  return c0 | (c1 << (b0 / 2));
 }
 int q = pulse_index(cache, b, s->room);
 if(q) {
  int k = pulses(q);
  uint32_t v = urow(n)[k] + urow(n)[k + 1];
  if(!v) {
   s->r->bad = 1;
   return 0;
  }
  uint32_t code = read_integer(s->r, v);
  s->room -= cache[q] + 1;
  unsigned cm = 0;
  if(k == 1) {
   memset(x, 0, (size_t)n * sizeof *x);
   unsigned pos = unit_pulse(x, n, code, g);
   cm = blocks == 1 ? 1 : 1u << (pos / (unsigned)(n / blocks));
  } else {
   unsigned energy = shape(x, n, k, code);
   if(blocks > 1)
    for(int j = 0, w = n / blocks; j < blocks; j++) {
     int any = 0;
     for(int i = 0; i < w; i++) any |= x[j * w + i] != 0;
     cm |= (unsigned)any << j;
    }
   float scale = g / sqrtf((float)energy + 1e-15f);
   for(int i = 0; i < n; i++) x[i] *= scale;
  }
  rotate(x, n, blocks, k, s->spread, (int)(cache - cache_bits50) + q);
  return blocks == 1 ? 1 : cm;
 }
 unsigned full = (1u << blocks) - 1;
 fill &= full;
 if(!fill) {
  memset(x, 0, (size_t)n * sizeof *x);
  return 0;
 }
 for(int k = 0; k < n; k++) {
  uint32_t r = randstep(s->seed);
  if(fold) x[k] = fold[k] + ((r & 0x8000) ? 1.f / 256 : -1.f / 256);
  else x[k] = (float)((int32_t)r >> 20);
 }
 normalize(x, n, g);
 return fold ? fill : full;
}
static void haar(float *x, int n, int stride) {
 for(int j = 0; j < n / 2; j++)
  for(int i = 0; i < stride; i++) {
   int k = 2 * j * stride + i;
   float a = .70710678f * x[k], b = .70710678f * x[k + stride];
   x[k] = a + b;
   x[k + stride] = a - b;
  }
}
static void layout(float *x, const float *src, int n, int count, int had, int deinterleave) {
 static const uint8_t order[] = {1, 0, 3, 0, 2, 1, 7, 0, 4, 3, 6, 1, 5, 2, 15, 0, 8, 7, 12, 3, 11, 4, 14, 1, 9, 6, 13, 2, 10, 5};
 float a[plen], *dst = x == src ? a : x;
 for(int i = 0; i < count; i++) {
  int p = had ? order[count - 2 + i] : i;
  for(int j = 0; j < n; j++) {
   if(deinterleave) dst[p * n + j] = src[j * count + i];
   else dst[j * count + i] = src[p * n + j];
  }
 }
 if(dst == a) memcpy(x, a, (size_t)n * (size_t)count * sizeof *x);
}
static unsigned band(struct spec *s, float *x, const float *fold, float *stored, int n, int b, int blocks, float g, unsigned fill) {
 static const uint8_t zip[] = {0, 1, 1, 1, 2, 3, 3, 3, 2, 3, 3, 3, 2, 3, 3, 3};
 static const uint8_t unzip[] = {0, 3, 12, 15, 48, 51, 60, 63, 192, 195, 204, 207, 240, 243, 252, 255};
 if(n == 1) {
  int bit = s->room >= 8 ? (int)read_raw(s->r, 1) : 0;
  if(s->room >= 8) s->room -= 8;
  *x = bit ? -1.f : 1.f;
  if(stored) *stored = *x;
  return 1;
 }
 int tf = s->tf, w = n / blocks, recombine = max(0, tf), had = blocks == 1, divide = 0;
 float low[plen];
 if(fold && (recombine || (!(w & 1) && tf < 0))) {
  memcpy(low, fold, (size_t)n * sizeof *fold);
  fold = low;
 }
 for(int j = 0; j < recombine; j++) {
  if(fold) haar(low, n >> j, 1 << j);
  fill = (unsigned)(zip[fill & 15] | zip[fill >> 4] << 2);
 }
 blocks >>= recombine;
 w <<= recombine;
 while(tf < 0 && !(w & 1)) {
  if(fold) haar(low, w, blocks);
  fill |= fill << blocks;
  blocks *= 2;
  w /= 2;
  tf++;
  divide++;
 }
 if(fold && blocks > 1) {
  layout(low, fold, w >> recombine, blocks << recombine, had, 1);
  fold = low;
 }
 unsigned cm = part(s, x, fold, n, b, blocks, s->lm, g, fill);
 if(blocks > 1) layout(x, x, w >> recombine, blocks << recombine, had, 0);
 for(int j = 0; j < divide; j++) {
  blocks /= 2;
  w *= 2;
  cm |= cm >> blocks;
  haar(x, w, blocks);
 }
 for(int j = 0; j < recombine; j++) {
  cm = unzip[cm];
  haar(x, n >> j, 1 << j);
 }
 blocks <<= recombine;
 if(stored) {
  float gain = sqrtf((float)n);
  for(int j = 0; j < n; j++) stored[j] = gain * x[j];
 }
 return cm & ((1u << blocks) - 1);
}
static unsigned stereo(struct spec *s, float *x, float *y, const float *fold, float *stored, int n, int b, int blocks, int intensity, unsigned fill) {
 if(n == 1) {
  unsigned cm = band(s, x, fold, stored, n, b, blocks, 1.f, fill);
  return cm | band(s, y, nullptr, nullptr, n, b, blocks, 1.f, fill);
 }
 int inv = 0, d, a = angle(s, n, &b, s->lm, blocks, 1, intensity, &d, &inv);
 int m = max(0, min(b, (b - d) / 2)), side = b - m, prev = s->room;
 float g0 = (float)(a == 0 ? 32767 : a == 16384 ? 0 : cosq(a)) / 32768.f;
 float g1 = (float)(a == 16384 ? 32767 : a == 0 ? 0 : cosq(16384 - a)) / 32768.f;
 if(n == 2) {
  const int skip = a != 0 && a != 16384 ? 8 : 0;
  float sign = 1;
  s->room -= skip;
  if(skip && read_raw(s->r, 1)) sign = -1;
  float *x2 = a > 8192 ? y : x, *y2 = a > 8192 ? x : y;
  unsigned mask = band(s, x2, fold, stored, n, b - skip, blocks, 1.f, fill);
  y2[0] = -sign * x2[1];
  y2[1] = sign * x2[0];
  for(int k = 0; k < 2; k++) {
   float mid = g0 * x[k], sid = g1 * y[k];
   x[k] = mid - sid;
   y[k] = mid + sid;
   if(inv) y[k] = -y[k];
  }
  return mask;
 }
 unsigned cm;
 if(a == 16384) fill = 0;
 if(m >= side) {
  cm = band(s, x, fold, stored, n, m, blocks, 1.f, fill);
  int rebate = m - (prev - s->room) - 24;
  cm |= band(s, y, nullptr, nullptr, n, side + (a && rebate > 0 ? rebate : 0), blocks, g1, 0);
 } else {
  cm = band(s, y, nullptr, nullptr, n, side, blocks, g1, 0);
  int rebate = side - (prev - s->room) - 24;
  cm |= band(s, x, fold, stored, n, m + (a != 16384 && rebate > 0 ? rebate : 0), blocks, 1.f, fill);
 }
 float xy = 0, yy = 0;
 for(int k = 0; k < n; k++) {
  xy += x[k] * y[k];
  yy += y[k] * y[k];
 }
 float el = g0 * g0 + yy - 2 * g0 * xy, er = g0 * g0 + yy + 2 * g0 * xy;
 if(el < .0006f || er < .0006f) memcpy(y, x, (size_t)n * sizeof *x);
 else {
  float l = 1 / sqrtf(el), r = 1 / sqrtf(er);
  for(int k = 0; k < n; k++) {
   float v = g0 * x[k];
   x[k] = l * (v - y[k]);
   y[k] = r * (v + y[k]);
  }
 }
 if(inv)
  for(int k = 0; k < n; k++) y[k] = -y[k];
 return cm;
}
static void read_spectrum(struct prefix *p, const struct long_plan *pl, float x[2][960], struct no_spectrum *state) {
 float (*e)[m] = state->e, (*e1)[m] = state->e1, (*e2)[m] = state->e2;
 uint32_t *seed = &state->seed;
 const struct plan *v = &pl->band;
 struct coder *r = &p->r;
 int budget = r->size * 8, bands = p->bands, ch = p->channels, lm = p->lm, unit = 1 << lm;
 static const int pred[4] = {29440, 26112, 21248, 16384}, rate[4] = {30147, 22282, 12124, 6554};
 float coef = (float)(p->intra ? 0 : pred[lm]) / 32768.f, beta = (float)(p->intra ? 4915 : rate[lm]) / 32768.f;
 if(ch == 1)
  for(int j = 0; j < bands; j++) e[0][j] = fmaxf(e[0][j], e[1][j]);
 for(int c = 0; c < ch; c++) {
  float prev = 0;
  for(int j = 0; j < bands; j++) {
   float d = (float)p->delta[c][j];
   e[c][j] = coef * fmaxf(-9, e[c][j]) + prev + d;
   prev += d - beta * d;
  }
 }
 for(int j = 0; j < bands; j++)
  if(v->fine[j] && tell(r) + ch * v->fine[j] <= budget)
   for(int c = 0; c < ch; c++) e[c][j] += ((float)read_raw(r, v->fine[j]) + .5f) / (float)(1 << v->fine[j]) - .5f;
 int dual = pl->dual, bal = v->balance, blocks = p->trans ? unit : 1, update = 1, low = 0;
 float norm[2][800] = {};
 unsigned cm[2][m] = {};
 for(int j = 0; j < bands; j++) {
  int t = tellq(r), n = unit * c_width(j), base = unit * edge[j];
  if(j > 0) bal -= t;
  if((base >= n || j == 1) && (update || !low)) low = j;
  struct spec s = {r, seed, budget * 8 - 8 * pl->anti - t - 1, band_logn[j], j, p->tf[j], p->spread, lm};
  int b = j < v->coded ? max(0, min(16383, min(s.room + 1, v->shape[j] + bal / min(3, v->coded - j)))) : 0;
  int f = -1;
  unsigned left = (1u << blocks) - 1, right = left;
  if(low && (p->spread != 3 || blocks > 1 || s.tf < 0)) {
   f = max(0, unit * edge[low] - n);
   int l = low - 1;
   while(unit * edge[l] > f) l--;
   int stop = low - 1;
   do stop++;
   while(stop < j && unit * edge[stop] < f + n);
   left = right = 0;
   do {
    left |= cm[0][l];
    right |= cm[1][l];
   } while(++l < stop);
  }
  if(j == pl->intensity && dual) {
   dual = 0;
   for(int k = 0; k < base; k++) norm[0][k] = .5f * (norm[0][k] + norm[1][k]);
  }
  if(dual) {
   cm[0][j] = band(&s, x[0] + base, f < 0 ? nullptr : norm[0] + f, norm[0] + base, n, b / 2, blocks, 1.f, left);
   cm[1][j] = band(&s, x[1] + base, f < 0 ? nullptr : norm[1] + f, norm[1] + base, n, b / 2, blocks, 1.f, right);
  } else if(ch == 1) cm[0][j] = cm[1][j] = band(&s, x[0] + base, f < 0 ? nullptr : norm[0] + f, norm[0] + base, n, b, blocks, 1.f, left);
  else cm[0][j] = cm[1][j] = stereo(&s, x[0] + base, x[1] + base, f < 0 ? nullptr : norm[0] + f, norm[0] + base, n, b, blocks, j >= pl->intensity, left | right);
  bal += v->shape[j] + t;
  update = b > 8 * n;
 }
 int anti = pl->anti && (int)read_raw(r, 1);
 int left = budget - tell(r);
 for(int i = 0; i < 2; i++)
  for(int j = 0; j < bands && left >= ch; j++)
   if(v->prio[j] == i && v->fine[j] < 8) {
    for(int c = 0; c < ch; c++) e[c][j] += ((float)read_raw(r, 1) - .5f) / (float)(1 << (v->fine[j] + 1));
    left -= ch;
   }
 if(anti) {
  for(int j = 0; j < bands; j++) {
   int w = c_width(j), n = unit * w, depth = (1 + v->shape[j]) / w / unit;
   float threshold = .5f * exp2f(-.125f * (float)depth);
   for(int c = 0; c < ch; c++) {
    unsigned mask = cm[c][j];
    if(mask == (1u << unit) - 1) continue;
    float a1 = e1[c][j], a2 = e2[c][j];
    if(ch == 1) {
     a1 = fmaxf(a1, e1[1][j]);
     a2 = fmaxf(a2, e2[1][j]);
    }
    float diff = fmaxf(0, e[c][j] - fminf(a1, a2));
    float gain = fminf(threshold, (lm == 3 ? 2.82842712f : 2.f) * exp2f(-diff)) / sqrtf((float)n);
    float *a = x[c] + edge[j] * unit;
    for(int k = 0; k < unit; k++)
     if(!(mask & (1u << k)))
      for(int z = 0; z < w; z++) a[z * unit + k] = (randstep(seed) & 0x8000u) ? gain : -gain;
    normalize(a, n, 1.f);
   }
  }
 }
 if(ch == 1) memcpy(e[1], e[0], (size_t)bands * sizeof(float));
 for(int c = 0; c < 2; c++) {
  if(p->silent)
   for(int j = 0; j < bands; j++) e[c][j] = -28.f;
  if(p->trans)
   for(int j = 0; j < bands; j++) e1[c][j] = fminf(e1[c][j], e[c][j]);
  else {
   memcpy(e2[c], e1[c], (size_t)bands * sizeof(float));
   memcpy(e1[c], e[c], (size_t)bands * sizeof(float));
  }
  for(int j = bands; j < m; j++) {
   e[c][j] = 0;
   e1[c][j] = e2[c][j] = -28;
  }
 }
 *seed = r->r;
}
