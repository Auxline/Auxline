// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "celt.h"
#include "dct.h"
#include "mdct.h"
#include "../vec.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
enum { m = nobands };
static const int edge[m + 1] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 34, 40, 48, 60, 78, 100};
static const uint8_t bandlogn[m] = {0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 8, 8, 16, 16, 16, 21, 21, 24, 29, 34, 36};
static const int normenergy[m] = {103, 100, 92, 85, 81, 77, 72, 70, 78, 75, 73, 71, 78, 74, 69, 72, 70, 74, 76, 71, 60};
static const uint8_t curve[][24] = {{0},
                                    {90, 80, 75, 69, 63, 56, 49, 40, 34, 29, 20, 18, 10, 0, 0, 0, 0, 0, 0, 0, 0},
                                    {110, 100, 90, 84, 78, 71, 65, 58, 51, 45, 39, 32, 26, 20, 12, 0, 0, 0, 0, 0, 0},
                                    {118, 110, 103, 93, 86, 80, 75, 70, 65, 59, 53, 47, 40, 31, 23, 15, 4, 0, 0, 0, 0},
                                    {126, 119, 112, 104, 95, 89, 83, 78, 72, 66, 60, 54, 47, 39, 32, 25, 17, 12, 1, 0, 0},
                                    {134, 127, 120, 114, 103, 97, 91, 85, 78, 72, 66, 60, 54, 47, 41, 35, 29, 23, 16, 10, 1},
                                    {144, 137, 130, 124, 113, 107, 101, 95, 88, 82, 76, 70, 64, 57, 51, 45, 39, 33, 26, 15, 1},
                                    {152, 145, 138, 132, 123, 117, 111, 105, 98, 92, 86, 80, 74, 67, 61, 55, 49, 43, 36, 20, 1},
                                    {162, 155, 148, 142, 133, 127, 121, 115, 108, 102, 96, 90, 84, 77, 71, 65, 59, 53, 46, 30, 1},
                                    {172, 165, 158, 152, 143, 137, 131, 125, 118, 112, 106, 100, 94, 87, 81, 75, 69, 63, 56, 45, 20},
                                    {200, 200, 200, 200, 200, 200, 200, 200, 198, 193, 188, 183, 178, 173, 168, 163, 158, 153, 148, 129, 104}};
static float mixweights[nosamples];
static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }
static int bits(uint32_t x) { return x ? 32 - __builtin_clz(x) : 0; }
static int pulses(int q) { return q < 8 ? q : (8 + (q & 7)) << ((q >> 3) - 1); }
static void initpulses(void);
void noinit(void) {
 mdctinit(mixweights);
 initpulses();
}
struct coder {
 uint8_t *dst;
 const uint8_t *source;
 int size, front, raw, used, hold, follows, bad;
 uint32_t lo, r;
};
static void byte(struct coder *s, int v) {
 if(s->front >= s->size) {
  s->bad = 1;
  return;
 }
 s->dst[s->front++] |= (uint8_t)v;
}
static void boundary(struct coder *s, int x) {
 if(x == 255) {
  s->follows++;
  return;
 }
 int carry = x >> 8;
 if(s->hold >= 0) byte(s, s->hold + carry);
 for(; s->follows; s->follows--) byte(s, 255 + carry);
 s->hold = x & 255;
}
static void renorm(struct coder *s) {
 while(s->r <= 0x800000) {
  boundary(s, (int)(s->lo >> 23));
  s->lo = (s->lo << 8) & 0x7fffffffu;
  s->r <<= 8;
  s->used += 8;
 }
}
static void symbol(struct coder *s, uint32_t a, uint32_t b, uint32_t total) {
 uint32_t step = s->r / total;
 if(a) {
  s->lo += s->r - step * (total - a);
  s->r = step * (b - a);
 } else s->r -= step * (total - b);
 renorm(s);
}
static int readbyte(struct coder *s) { return s->front < s->size ? s->source[s->front++] : 0; }
static void expandrange(struct coder *s) {
 while(s->r <= 0x800000) {
  int previous = s->hold;
  s->hold = readbyte(s);
  unsigned data = (unsigned)((previous << 8 | s->hold) >> 1);
  s->lo = ((s->lo << 8) + (255u & ~data)) & 0x7fffffffu;
  s->r <<= 8;
  s->used += 8;
 }
}
static int readbit(struct coder *s, int exp) {
 uint32_t rare = s->r >> exp;
 int v = s->lo < rare;
 if(v) s->r = rare;
 else {
  s->lo -= rare;
  s->r -= rare;
 }
 expandrange(s);
 return v;
}
static uint32_t slot(const struct coder *s, uint32_t total) {
 uint32_t k = s->lo / (s->r / total) + 1;
 return k < total ? total - k : 0;
}
static void advance(struct coder *s, uint32_t a, uint32_t b, uint32_t total) {
 uint32_t step = s->r / total, tail = step * (total - b);
 s->lo -= tail;
 s->r = a ? step * (b - a) : s->r - tail;
 expandrange(s);
}
static unsigned readraw(struct coder *s, int n) {
 if(!n) return 0;
 if(s->raw + n > s->size * 8) {
  s->bad = 1;
  return 0;
 }
 int pos = s->size - 1 - s->raw / 8;
 uint32_t word;
 if(pos >= 3) {
  word = readbe32(s->source + pos - 3);
 } else {
  word = s->source[pos];
  if(pos) word |= (uint32_t)s->source[pos - 1] << 8;
  if(pos == 2) word |= (uint32_t)s->source[0] << 16;
 }
 unsigned value = (word >> (s->raw & 7)) & ((1u << n) - 1);
 s->raw += n;
 s->used += n;
 return value;
}
static uint32_t readinteger(struct coder *s, uint32_t total) {
 int low = max(0, bits(total - 1) - 8);
 uint32_t ft = ((total - 1) >> low) + 1;
 uint32_t high = slot(s, ft);
 advance(s, high, high + 1, ft);
 uint32_t val = (high << low) | readraw(s, low);
 if(val >= total) {
  s->bad = 1;
  return 0;
 }
 return val;
}
static void bit(struct coder *s, int value, int exp) {
 uint32_t rare = s->r >> exp;
 s->r -= rare;
 if(value) {
  s->lo += s->r;
  s->r = rare;
 }
 renorm(s);
}
static void raw(struct coder *s, uint32_t x, int n) {
 if(s->raw + n > s->size * 8) {
  s->bad = 1;
  return;
 }
 for(int left = n; left > 0;) {
  int shift = s->raw & 7, bits = min(8 - shift, left);
  s->dst[s->size - 1 - s->raw / 8] |= (uint8_t)((x & ((1u << bits) - 1)) << shift);
  x >>= bits;
  left -= bits;
  s->raw += bits;
 }
 s->used += n;
}
static void integer(struct coder *s, uint32_t value, uint32_t total) {
 int low = max(0, bits(total - 1) - 8);
 uint32_t h = value >> low;
 symbol(s, h, h + 1, ((total - 1) >> low) + 1);
 if(low) raw(s, value, low);
}
static int tell(const struct coder *s) { return s->used - bits(s->r); }
static int tellq(const struct coder *s) {
 static const uint16_t threshold[8] = {35733, 38967, 42495, 46340, 50535, 55109, 60097, 65535};
 int l = bits(s->r);
 unsigned r = s->r >> (l - 16), q = (r >> 12) - 8;
 return 8 * (s->used - l) - (int)(q + (r > threshold[q]));
}
static int finish(struct coder *s) {
 int l = 32 - bits(s->r);
 uint32_t mask = 0x7fffffffu >> l;
 uint32_t end = (s->lo + mask) & ~mask;
 if((end | mask) >= s->lo + s->r) {
  ++l;
  mask >>= 1;
  end = (s->lo + mask) & ~mask;
 }
 int significant = l;
 while(l > 0) {
  boundary(s, (int)(end >> 23));
  end = (end << 8) & 0x7fffffffu;
  l -= 8;
 }
 if(s->hold >= 0 || s->follows) boundary(s, 0);
 return !s->bad && s->front + (s->raw / 8) <= s->size && (s->front + (s->raw / 8) < s->size || (s->raw % 8) <= 8 - (significant - 1) % 8 - 1);
}
static int cwidth(int j) { return edge[j + 1] - edge[j]; }
struct plan { int coded, balance, shape[m], fine[m], prio[m]; };
static int packetsize(const uint8_t **q, const uint8_t *end) {
 if(*q == end) return -1;
 unsigned byte = *(*q)++;
 if(byte < 252) return (int)byte;
 if(*q == end) return -1;
 return (int)(byte + 4u * (*(*q)++));
}
int packetparse(const uint8_t *packet, int length, struct nopacket *out, int *consumed) {
 if(length < 1 || packet[0] < 128) return -1;
 unsigned toc = packet[0], config = toc >> 3, code = toc & 3;
 int samples = 120 << (config & 3);
 if(!out && !consumed && !code) return length <= 1 + 1275 ? samples : -2;
 const uint8_t *q = packet + 1, *end = packet + length;
 int count = code == 0 ? 1 : 2, vbr = code == 2;
 if(code == 3) {
  if(q == end) return -2;
  const unsigned control = *q++;
  count = (int)(control & 63);
  vbr = (control & 128) != 0;
  if(!count || count > 5760 / samples) return -2;
  if(control & 64) {
   unsigned n;
   do {
    if(q == end) return -2;
    n = *q++;
    unsigned pad = n == 255 ? 254 : n;
    if((int)pad > end - q) return -2;
    end -= pad;
   } while(n == 255);
  }
 }
 if(out) *out = (struct nopacket){.config = (int)config, .channels = 1 + (int)((toc >> 2) & 1), .samples = samples, .frames = count};
 int total = 0;
 if(vbr) {
  for(int i = 0; i < count - 1; i++) {
   int n = packetsize(&q, end);
   if(n < 0) return -2;
   if(out) out->length[i] = (uint16_t)n;
   total += n;
  }
 }
 int remain = (int)(end - q), last;
 if(consumed) {
  last = packetsize(&q, end);
  if(last < 0) return -2;
  total = vbr ? total + last : count * last;
  if(total > end - q) return -2;
  *consumed = (int)(q - packet) + total + (int)((packet + length) - end);
 } else {
  if(!vbr && remain % count) return -2;
  last = vbr ? remain - total : remain / count;
  if(last < 0 || last > 1275) return -2;
 }
 if(out)
  for(int i = vbr ? count - 1 : 0; i < count; i++) out->length[i] = (uint16_t)last;
 if(out) out->payloadoffset = (int)(q - packet);
 return count * samples;
}
struct prefix {
 struct coder r;
 int bands, channels, lm, trans, intra, spread, silent, pitch, gain, tap, trim, tf[m], boost[m], delta[2][m];
};
static const uint8_t probability[4][2][m][2] = {
{
{{72, 127}, {65, 129}, {66, 128}, {65, 128}, {64, 128}, {62, 128}, {64, 128}, {64, 128}, {92, 78},  {92, 79}, {92, 78},
 {90, 79},  {116, 41}, {115, 40}, {114, 40}, {132, 26}, {132, 26}, {145, 17}, {161, 12}, {176, 10}, {177, 11}},
{{24, 179}, {48, 138}, {54, 135}, {54, 132}, {53, 134}, {56, 133}, {55, 132}, {55, 132}, {61, 114}, {70, 96}, {74, 88},
 {75, 88},  {87, 74},  {89, 66},  {91, 67},  {100, 59}, {108, 50}, {120, 40}, {122, 37}, {97, 43},  {78, 50}},
},
{
{{83, 78},  {84, 81},  {88, 75},  {86, 74},  {87, 71},  {90, 73},  {93, 74}, {93, 74}, {109, 40}, {114, 36}, {117, 34},
 {117, 34}, {143, 17}, {145, 18}, {146, 19}, {162, 12}, {165, 10}, {178, 7}, {189, 6}, {190, 8},  {177, 9}},
{{23, 178}, {54, 115}, {63, 102}, {66, 98},  {69, 99},  {74, 89},  {71, 91},  {73, 91},  {78, 89}, {86, 80}, {92, 66},
 {93, 64},  {102, 59}, {103, 60}, {104, 60}, {117, 52}, {123, 44}, {138, 35}, {133, 31}, {97, 38}, {77, 45}},
},
{
{{61, 90},  {93, 60},  {105, 42}, {107, 41}, {110, 45}, {116, 38}, {113, 38}, {112, 38}, {124, 26}, {132, 27}, {136, 19},
 {140, 20}, {155, 14}, {159, 16}, {158, 18}, {170, 13}, {177, 10}, {187, 8},  {192, 6},  {175, 9},  {159, 10}},
{{21, 178}, {59, 110}, {71, 86},  {75, 85},  {84, 83},  {91, 66},  {88, 73},  {87, 72},  {92, 75}, {98, 72}, {105, 58},
 {107, 54}, {115, 52}, {114, 55}, {112, 56}, {129, 51}, {132, 40}, {150, 33}, {140, 29}, {98, 35}, {77, 42}},
},
{
{{42, 121}, {96, 66},  {108, 43}, {111, 40}, {117, 44}, {123, 32}, {120, 36}, {119, 33}, {127, 33}, {134, 34}, {139, 21},
 {147, 23}, {152, 20}, {158, 25}, {154, 26}, {166, 21}, {173, 16}, {184, 13}, {184, 10}, {150, 13}, {139, 15}},
{{22, 178}, {63, 114}, {74, 82},  {84, 83},  {92, 82},  {103, 62}, {96, 72},  {96, 67},  {101, 73}, {107, 72}, {113, 55},
 {118, 52}, {125, 52}, {118, 52}, {117, 55}, {135, 49}, {137, 39}, {157, 32}, {145, 29}, {97, 33},  {77, 40}},
},
};
static int gaindelta(struct coder *s, int room, const uint8_t p[2]) {
 if(room < 15) {
  if(room < 1) return -1;
  if(room == 1) return -readbit(s, 1);
  unsigned x = slot(s, 4);
  if(x < 2) {
   advance(s, 0, 2, 4);
   return 0;
  }
  advance(s, x, x + 1, 4);
  return x == 2 ? -1 : 1;
 }
 unsigned z = p[0] * 128u, d = p[1] * 64u, code = slot(s, 32768);
 if(code < z) {
  advance(s, 0, z, 32768);
  return 0;
 }
 unsigned a = z, f = ((32736 - z) * (16384 - d) >> 15) + 1;
 int k = 1;
 while(code >= a + 2 * f) {
  a += 2 * f;
  f = ((2 * (f - 1) * d) >> 15) + 1;
  k++;
 }
 unsigned pos = code >= a + f;
 a += pos * f;
 advance(s, a, a + f < 32768 ? a + f : 32768, 32768);
 return pos ? k : -k;
}
static int icdf(struct coder *s, const uint8_t *pdf, unsigned total) {
 unsigned x = slot(s, total), i = 0, a = 0;
 while(x >= total - pdf[i]) {
  a = total - pdf[i];
  i++;
 }
 advance(s, a, total - pdf[i], total);
 return (int)i;
}
static const uint8_t longcap[8][m] = {
{224, 224, 224, 224, 224, 224, 224, 224, 160, 160, 160, 160, 185, 185, 185, 178, 178, 168, 134, 61, 37},
{224, 224, 224, 224, 224, 224, 224, 224, 240, 240, 240, 240, 207, 207, 207, 198, 198, 183, 144, 66, 40},
{160, 160, 160, 160, 160, 160, 160, 160, 185, 185, 185, 185, 193, 193, 193, 183, 183, 172, 138, 64, 38},
{240, 240, 240, 240, 240, 240, 240, 240, 207, 207, 207, 207, 204, 204, 204, 193, 193, 180, 143, 66, 40},
{185, 185, 185, 185, 185, 185, 185, 185, 193, 193, 193, 193, 193, 193, 193, 183, 183, 172, 138, 65, 39},
{207, 207, 207, 207, 207, 207, 207, 207, 204, 204, 204, 204, 201, 201, 201, 188, 188, 176, 141, 66, 40},
{193, 193, 193, 193, 193, 193, 193, 193, 193, 193, 193, 193, 194, 194, 194, 184, 184, 173, 139, 65, 39},
{204, 204, 204, 204, 204, 204, 204, 204, 201, 201, 201, 201, 198, 198, 198, 187, 187, 175, 140, 66, 40},
};
static int readprefix(const uint8_t *data, int len, struct prefix *p, int bands, int channels, int lm) {
 static const uint8_t tap[] = {2, 1, 0}, spread[] = {25, 23, 2, 0}, trim[] = {126, 124, 119, 109, 87, 41, 19, 9, 4, 2, 0};
 static const int8_t mode[4][8] = {{0, -1, 0, -1, 0, -1, 0, -1}, {0, -1, 0, -2, 1, 0, 1, -1}, {0, -2, 0, -3, 2, 0, 1, -1}, {0, -2, 0, -3, 3, 0, 1, -1}};
 const int8_t *tf = mode[lm];
 if(len < 2 || len > 1275) return -1;
 *p = (struct prefix){.r = {.source = data, .size = len, .used = 9, .r = 128}, .bands = bands, .channels = channels, .lm = lm};
 struct coder *r = &p->r;
 r->hold = readbyte(r);
 r->lo = 127u - ((unsigned)r->hold >> 1);
 expandrange(r);
 int budget = 8 * len;
 p->silent = tell(r) >= budget || (tell(r) == 1 && readbit(r, 15));
 if(p->silent) r->used += budget - tell(r);
 if(tell(r) + 16 <= budget && readbit(r, 1)) {
  int octave = (int)readinteger(r, 6);
  p->pitch = (16 << octave) + (int)readraw(r, 4 + octave) - 1;
  p->gain = 1 + (int)readraw(r, 3);
  if(tell(r) + 2 <= budget) p->tap = icdf(r, tap, 4);
 }
 if(lm && tell(r) + 3 <= budget) p->trans = readbit(r, 3);
 if(tell(r) + 3 <= budget) p->intra = readbit(r, 3);
 for(int j = 0; j < bands; j++)
  for(int c = 0; c < channels; c++) p->delta[c][j] = gaindelta(r, budget - tell(r), probability[lm][p->intra][j]);
 int lp = p->trans ? 2 : 4, res = lm && tell(r) + lp + 1 <= budget, curr = 0, changed = 0, i = 4 * p->trans;
 for(int j = 0; j < bands; j++) {
  if(tell(r) + lp <= budget - res) {
   curr ^= readbit(r, lp);
   changed |= curr;
  }
  p->tf[j] = curr;
  lp = p->trans ? 4 : 5;
 }
 if(res && tf[i + changed] != tf[i + 2 + changed]) i += 2 * readbit(r, 1);
 for(int j = 0; j < bands; j++) p->tf[j] = tf[i + p->tf[j]];
 p->spread = tell(r) + 4 <= budget ? icdf(r, spread, 32) : 2;
 int left = 8 * budget, logp = 6;
 for(int j = 0; j < bands; j++) {
  int width = (channels * cwidth(j)) << lm, step = min(8 * width, max(48, width));
  int limit = width * (longcap[2 * lm + channels - 1][j] + 64) / 4;
  lp = logp;
  while(tellq(r) + 8 * lp < left && p->boost[j] < limit && readbit(r, lp)) {
   p->boost[j] += step;
   left -= step;
   lp = 1;
  }
  if(p->boost[j]) logp = max(2, logp - 1);
 }
 p->trim = tellq(r) + 48 <= left ? icdf(r, trim, 128) : 5;
 return r->bad ? -1 : 0;
}
struct longplan {
 struct plan band;
 int intensity, dual, anti;
};
typedef int index8 [[gnu::vector_size(32)]];
typedef uint8_t byte8 [[gnu::vector_size(8)]];
static const index8 lanes = {0, 1, 2, 3, 4, 5, 6, 7};
static index8 choose(index8 yes, index8 a, index8 b) { return (a & yes) | (b & ~yes); }
static float dot(const float *x, const float *y, int n) {
 f8 sum = {};
 for(int i = 0; i < n; i += 8) sum += (f8)((index8)(load8(x + i) * load8(y + i)) & (lanes + i < n));
 return sum8(sum);
}
union perband {
 index8 row[3];
 int at[24];
};
struct limits { union perband size, shift, cap, over, boost; };
static void curvebits(const struct limits *l, int i, union perband *v) {
 for(int k = 0; k < 3; k++) {
  index8 t = l->cap.row[k];
  if(i < 11) {
   byte8 c;
   __builtin_memcpy_inline(&c, curve[i] + 8 * k, sizeof c);
   t = l->size.row[k] * __builtin_convertvector(c, index8) >> 2;
  }
  const index8 full = t + l->shift.row[k];
  v->row[k] = full & (t > 0) & (full > 0);
  if(i) v->row[k] += l->boost.row[k];
 }
}
static int clip(const struct limits *l, const union perband *v, int floor, union perband *out) {
 int top = 0, sum = 0;
 for(int k = 2; k >= 0 && !top; k--) top = __builtin_reduce_max((lanes + 8 * k + 1) & (v->row[k] > l->over.row[k]));
 for(int k = 0; k < 3; k++) {
  const index8 x = v->row[k], cap = l->cap.row[k];
  out->row[k] = choose(lanes + 8 * k < top, choose(x < cap, x, cap), floor & (x >= floor));
  sum += __builtin_reduce_add(out->row[k]);
 }
 return sum;
}
static struct longplan allocation(struct prefix *s, bool preferdual) {
 const bool writing = s->r.dst;
 static const uint8_t lf[m + 1] = {0, 8, 13, 16, 19, 21, 23, 24, 26, 27, 28, 29, 30, 31, 32, 32, 33, 34, 34, 35, 36, 36};
 struct longplan result = {};
 struct plan *p = &result.band;
 struct coder *r = &s->r;
 int bands = s->bands, ch = s->channels, lm = s->lm, unit = 1 << lm, floor = 8 * ch, total = max(0, r->size * 64 - tellq(r) - 1);
 if(s->trans && lm >= 2 && total >= (lm + 2) * 8) {
  result.anti = 1;
  total -= 8;
 }
 int skip = total >= 8 ? 8 : 0;
 total -= skip;
 int is = ch == 2 && total >= lf[bands] ? lf[bands] : 0;
 total -= is;
 int ds = is && total >= 8 ? 8 : 0;
 total -= ds;
 struct limits l = {};
 union perband base, next, v, alloc;
 int start = 0;
 for(int j = 0; j < bands; j++) {
  int n = cwidth(j) * unit;
  l.size.at[j] = ch * n;
  l.shift.at[j] = ((l.size.at[j] * (s->trim - 5 - lm) * (bands - 1 - j) * 8) >> 6) - (n == 1 ? floor : 0);
  l.cap.at[j] = l.size.at[j] * (longcap[2 * lm + ch - 1][j] + 64) / 4;
  l.over.at[j] = max(floor, 3 * n / 2) - 1;
  l.boost.at[j] = s->boost[j];
  if(s->boost[j]) start = j;
 }
 int low = 0, high = 11;
 while(low + 1 < high) {
  int i = (low + high) / 2;
  curvebits(&l, i, &v);
  if(clip(&l, &v, floor, &alloc) > total) high = i;
  else low = i;
 }
 curvebits(&l, low, &base);
 curvebits(&l, high, &next);
 int a = 0, sum = 0;
 for(int step = 64; step;) {
  step /= 2;
  for(int k = 0; k < 3; k++) {
   const index8 rise = next.row[k] - base.row[k];
   v.row[k] = base.row[k] + ((a + step) * (rise & (rise > 0)) >> 6);
  }
  sum = clip(&l, &v, floor, &alloc);
  if(sum <= total) a += step;
 }
 int used = bands;
 for(; used > start + 1; used--) {
  int span = edge[used];
  int j = used - 1, left = total - sum, bulk = left / span, rem = left % span;
  int bits = alloc.at[j] + bulk * cwidth(j) + max(0, rem - edge[j]);
  if(bits > max(l.over.at[j], floor + 7)) {
   if(writing) {
    bit(r, 1, 1);
    break;
   }
   if(readbit(r, 1)) break;
   sum += 8;
   bits -= 8;
  }
  sum -= alloc.at[j] + is;
  if(is) is = lf[j];
  alloc.at[j] = bits >= floor ? floor : 0;
  sum += alloc.at[j] + is;
 }
 if(used == start + 1) total += skip;
 if(is) {
  if(writing) {
   result.intensity = used;
   integer(r, (unsigned)used, (unsigned)(used + 1));
  } else result.intensity = (int)readinteger(r, (unsigned)(used + 1));
 }
 if(result.intensity <= 0) {
  total += ds;
  ds = 0;
 }
 if(ds) {
  if(writing) {
   bit(r, preferdual, 1);
   result.dual = preferdual;
  } else result.dual = readbit(r, 1);
 }
 int span = edge[used];
 int left = total - sum, bulk = left / span, rem = left % span, c = 0;
 for(int j = 0; j < used; j++) {
  int w = cwidth(j), n = unit * w, t = min(rem, w);
  rem -= t;
  int offered = alloc.at[j] + bulk * w + t + c, shape = min(offered, l.cap.at[j]);
  int den = ch * n + (ch == 2 && n > 2 && !result.dual && j < result.intensity), log = den * (bandlogn[j] + 8 * lm), bias = log / 2 - 21 * den;
  if(n == 2) bias += 2 * den;
  int f = 0, prio = 1;
  if(n == 1) shape = min(offered, floor);
  else {
   if(shape + bias < 16 * den) bias += log / 4;
   else if(shape + bias < 24 * den) bias += log / 8;
   f = min(8, min(shape >> (2 + ch), max(0, shape + bias + 4 * den) / (8 * den)));
   prio = f * 8 * den >= shape + bias;
  }
  int excess = offered - shape;
  shape -= floor * f;
  if(excess) {
   int extra = min(excess >> (2 + ch), 8 - f);
   f += extra;
   prio = floor * extra >= excess - c;
   excess -= floor * extra;
  }
  p->fine[j] = f;
  p->prio[j] = prio;
  p->shape[j] = shape;
  c = excess;
 }
 for(int j = used; j < bands; j++) {
  p->fine[j] = alloc.at[j] / floor;
  p->prio[j] = alloc.at[j] < floor;
 }
 p->coded = used;
 p->balance = c;
 return result;
}
#include "spectrum.h"
static f8 filter(const float *x, struct celtfilter f) {
 static const float a[3][3] = {{.306640625f, .217041015625f, .129638671875f}, {.4638671875f, .26806640625f, 0.f}, {.7998046875f, .10009765625f, 0.f}};
 if(!f.gain) return (f8){};
 const float *h = a[f.tap];
 f8 v[5];
 x -= max(f.pitch, 15) + 2;
 for(int k = 0; k < 5; k++) v[k] = load8(x + k);
 return ((float)f.gain * .09375f) * (h[0] * v[2] + h[1] * (v[1] + v[3]) + h[2] * (v[0] + v[4]));
}
static bool celtframe(struct nocelt *st, const uint8_t *payload, int n, float *pcm, int bands, int ch, int lm) {
 struct prefix p;
 if(readprefix(payload, n, &p, bands, ch, lm)) return false;
 struct longplan plan = allocation(&p, false);
 float x[2][960];
 struct nospectrum spectrum = st->spectrum;
 readspec(&p, &plan, x, &spectrum);
 if(p.r.bad || tell(&p.r) > p.r.size * 8) return false;
 st->spectrum = spectrum;
 struct celtfilter next = {p.pitch, p.gain, p.tap};
 int blocks = 1 << lm, frames = 120 * blocks, filled = edge[bands] * blocks;
 const bool filtered = st->previous.gain || st->filter.gain || next.gain;
 const size_t keep = _Countof(st->history[0]) - (size_t)frames;
 float transformed[960];
 for(int c = 0; c < 2; c++) {
  if(c < ch) {
   for(int j = 0; j < bands; j++) {
    const float gain = p.silent ? 0 : exp2f(fminf(32.f, st->spectrum.e[c][j] + (float)normenergy[j] / 16.f)) / 32768.f;
    for(int i = edge[j] * blocks; i < edge[j + 1] * blocks; i++) x[c][i] *= gain;
   }
   memset(x[c] + filled, 0, (size_t)(frames - filled) * sizeof *x[c]);
   if(p.trans)
    for(int k = 0; k < blocks; k++) {
     float block[120];
     for(int i = 0; i < 120; i++) block[i] = x[c][blocks * i + k];
     dctrun(block, transformed + 120 * k, 120);
    }
   else dctrun(x[c], transformed, frames);
  }
  float buf[1024 + 960];
  float *history = st->history[c];
  float *y = filtered ? buf + 1024 : history + keep;
  if(filtered) memcpy(buf, history, sizeof st->history[c]);
  else memmove(history, history + frames, keep * sizeof *history);
  if(p.trans)
   for(int k = 0; k < blocks; k++) unmdct(transformed + 120 * k, y + 120 * k, st->tail[c], 120);
  else unmdct(transformed, y, st->tail[c], frames);
  if(filtered) {
   for(int i = 0; i < frames; i += 8) {
    f8 mix;
    if(i < 2 * nosamples) {
     const bool first = i < nosamples;
     const f8 f = load8(mixweights + (first ? i : i - nosamples));
     mix = (1.f - f) * filter(y + i, first ? st->previous : st->filter) + f * filter(y + i, first ? st->filter : next);
    } else mix = filter(y + i, next);
    store8(y + i, load8(y + i) + mix);
   }
   memcpy(history, buf + frames, sizeof st->history[c]);
  }
 }
 for(int i = 0; i < frames; i += 8) {
  f8 y[2];
  for(int c = 0; c < 2; c++) {
   const f8 none = {}, fall = {.85f, .7225f, .614125f, .52200625f, .4437053125f, .377149515625f, .32057708828125f, .2724905250390625f};
   f8 v = load8(st->history[c] + keep + i);
   v += fall[0] * __builtin_shufflevector(none, v, 0, 8, 9, 10, 11, 12, 13, 14);
   v += fall[1] * __builtin_shufflevector(none, v, 0, 1, 8, 9, 10, 11, 12, 13);
   v += fall[3] * __builtin_shufflevector(none, v, 0, 1, 2, 3, 8, 9, 10, 11);
   y[c] = v + fall * st->last[c];
   st->last[c] = y[c][7];
  }
  store8(pcm + 2 * i, __builtin_shufflevector(y[0], y[1], 0, 8, 1, 9, 2, 10, 3, 11));
  store8(pcm + 2 * i + 8, __builtin_shufflevector(y[0], y[1], 4, 12, 5, 13, 6, 14, 7, 15));
 }
 st->previous = lm ? next : st->filter;
 st->filter = next;
 return true;
}
static bool celtparsed(struct nocelt *st, const uint8_t *packet, const struct nopacket *p, float *pcm) {
 const int ends[] = {13, 17, 19, 21};
 int bands = ends[(p->config - 16) / 4], lm = p->config & 3;
 const uint8_t *q = packet + p->payloadoffset;
 for(int j = 0; j < p->frames; j++) {
  if(!celtframe(st, q, p->length[j], pcm + 2 * p->samples * j, bands, p->channels, lm)) return false;
  q += p->length[j];
 }
 return true;
}
