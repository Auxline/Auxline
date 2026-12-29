// SPDX-License-Identifier: Apache-2.0
#include "audio/audio.h"
#include "audio/opus.h"
enum { nosamples= 120, nobands= 21 };
struct nochannel {
 float old[nosamples];
 float z, energy[nobands];
};
struct nostate {
 struct nochannel channel[2];
 u32 phase;
 int profile;
};
struct nopacket {
 int config, channels, samples, frames, bodyoff;
 u16 length[48];
};
struct celtflt { int pitch, gain, tap; };
struct nospec {
 float e[2][nobands], e1[2][nobands], e2[2][nobands];
 u32 seed;
};
struct nocelt {
 struct nospec spectrum;
 float history[2][1024], tail[2][120], last[2];
 struct celtflt filter, previous;
};
enum { m= nobands };
static const int edge[m + 1]= {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 34, 40, 48, 60, 78, 100};
static const u8 bandlogn[m]= {0, 0, 0, 0, 0, 0, 0, 0, 8, 8, 8, 8, 16, 16, 16, 21, 21, 24, 29, 34, 36};
static const int normen[m]= {103, 100, 92, 85, 81, 77, 72, 70, 78, 75, 73, 71, 78, 74, 69, 72, 70, 74, 76, 71, 60};
static const u8 curve[][24]= {{0},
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
static float mixw[nosamples];
static int bits(u32 x) { return x ? 32 - clz(x) : 0; }
static const u8 pulses[]= {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16,  18,  20,  22, 24,
                           26, 28, 30, 32, 36, 40, 44, 48, 52, 56, 60, 64, 72, 80, 88, 96, 104, 112, 120, 128};
static void pulsinit(void);
static void noinit(void) {
 mdctinit(mixw);
 pulsinit();
}
struct coder {
 u8 *dst;
 const u8 *source;
 int size, front, raw, used, hold, follows, held;
 u32 lo, r;
 u64 tail;
};
static void byte(struct coder *s, int v) { s->dst[s->front++]|= (u8)v; }
static void boundary(struct coder *s, int x) {
 if(x == 255) {
  s->follows++;
  return;
 }
 int carry= x >> 8;
 if(s->hold >= 0) byte(s, s->hold + carry);
 for(; s->follows; s->follows--) byte(s, 255 + carry);
 s->hold= x & 255;
}
static void renorm(struct coder *s) {
 while(s->r <= 0x800000) {
  boundary(s, (int)(s->lo >> 23));
  s->lo= (s->lo << 8) & 0x7fffffffu;
  s->r<<= 8;
  s->used+= 8;
 }
}
force void symbol(struct coder *s, u32 a, u32 b, u32 total) {
 u32 step= s->r / total;
 if(a) {
  s->lo+= s->r - step * (total - a);
  s->r= step * (b - a);
 } else s->r-= step * (total - b);
 renorm(s);
}
static int readbyte(struct coder *s) { return s->front < s->size ? s->source[s->front++] : 0; }
static void widen(struct coder *s) {
 while(s->r <= 0x800000) {
  int previous= s->hold;
  s->hold= readbyte(s);
  unsigned data= (unsigned)((previous << 8 | s->hold) >> 1);
  s->lo= ((s->lo << 8) + (255u & ~data)) & 0x7fffffffu;
  s->r<<= 8;
  s->used+= 8;
 }
}
static int readbit(struct coder *s, int exp) {
 u32 rare= s->r >> exp;
 int v= s->lo < rare;
 if(v) s->r= rare;
 else {
  s->lo-= rare;
  s->r-= rare;
 }
 widen(s);
 return v;
}
static u32 slot(const struct coder *s, u32 total) {
 u32 k= s->lo / (s->r / total) + 1;
 return k < total ? total - k : 0;
}
static void advance(struct coder *s, u32 a, u32 b, u32 total) {
 u32 step= s->r / total, tail= step * (total - b);
 s->lo-= tail;
 s->r= a ? step * (b - a) : s->r - tail;
 widen(s);
}
static unsigned readraw(struct coder *s, int n) {
 if(!n) return 0;
 int pos= s->size - 1 - s->raw / 8;
 u32 word;
 if(pos >= 3) {
  word= readbe32(s->source + pos - 3);
 } else {
  word= s->source[pos];
  if(pos) word|= (u32)s->source[pos - 1] << 8;
  if(pos == 2) word|= (u32)s->source[0] << 16;
 }
 unsigned value= (word >> (s->raw & 7)) & ((1u << n) - 1);
 s->raw+= n;
 s->used+= n;
 return value;
}
static u32 readint(struct coder *s, u32 total) {
 int low= max(0, bits(total - 1) - 8);
 u32 ft= ((total - 1) >> low) + 1;
 u32 high= slot(s, ft);
 advance(s, high, high + 1, ft);
 return (high << low) | readraw(s, low);
}
static void bit(struct coder *s, int value, int exp) {
 u32 rare= s->r >> exp;
 s->r-= rare;
 if(value) {
  s->lo+= s->r;
  s->r= rare;
 }
 renorm(s);
}
static void raw(struct coder *s, u32 x, int n) {
 s->tail|= (u64)(x & ((1u << n) - 1)) << s->held;
 s->held+= n;
 s->used+= n;
 if(s->held < 32) return;
 s->raw+= 32;
 writebe32(s->dst + s->size - s->raw / 8, (u32)s->tail);
 s->tail>>= 32;
 s->held-= 32;
}
static void integer(struct coder *s, u32 value, u32 total) {
 int low= max(0, bits(total - 1) - 8);
 u32 h= value >> low;
 symbol(s, h, h + 1, ((total - 1) >> low) + 1);
 raw(s, value, low);
}
static int tell(const struct coder *s) { return s->used - bits(s->r); }
static int tellq(const struct coder *s) {
 static const u16 threshold[8]= {35733, 38967, 42495, 46340, 50535, 55109, 60097, 65535};
 int l= bits(s->r);
 unsigned r= s->r >> (l - 16), q= (r >> 12) - 8;
 return 8 * (s->used - l) - (int)(q + (r > threshold[q]));
}
static void finish(struct coder *s) {
 int l= 32 - bits(s->r);
 u32 mask= 0x7fffffffu >> l;
 u32 end= (s->lo + mask) & ~mask;
 if((end | mask) >= s->lo + s->r) {
  ++l;
  mask>>= 1;
  end= (s->lo + mask) & ~mask;
 }
 while(l > 0) {
  boundary(s, (int)(end >> 23));
  end= (end << 8) & 0x7fffffffu;
  l-= 8;
 }
 if(s->hold >= 0 || s->follows) boundary(s, 0);
 for(u8 *to= s->dst + s->size - s->raw / 8; s->held > 0; s->held-= 8, s->tail>>= 8) *--to|= (u8)s->tail;
}
static int cwidth(int j) { return edge[j + 1] - edge[j]; }
struct plan { int coded, balance, shape[m], fine[m], prio[m]; };
static int pktsize(const u8 **q) {
 unsigned byte= *(*q)++;
 return (int)(byte < 252 ? byte : byte + 4u * (*(*q)++));
}
static int pktparse(const u8 *packet, int length, struct nopacket *out) {
 if(length < 1 || packet[0] < 128) return -1;
 unsigned toc= packet[0], config= toc >> 3, code= toc & 3;
 int samples= 120 << (config & 3);
 if(!out && !code) return samples;
 const u8 *q= packet + 1, *end= packet + length;
 int count= code == 0 ? 1 : 2, vbr= code == 2;
 if(code == 3) {
  const unsigned control= *q++;
  count= (int)(control & 63);
  vbr= (control & 128) != 0;
  if(control & 64) {
   unsigned n;
   do {
    n= *q++;
    end-= n == 255 ? 254 : n;
   } while(n == 255);
  }
 }
 if(out) *out= (struct nopacket){.config= (int)config, .channels= 1 + (int)((toc >> 2) & 1), .samples= samples, .frames= count};
 int total= 0;
 if(vbr) {
  for(int i= 0; i < count - 1; i++) {
   int n= pktsize(&q);
   if(out) out->length[i]= (u16)n;
   total+= n;
  }
 }
 int remain= (int)(end - q), last= vbr ? remain - total : remain / count;
 if(out)
  for(int i= vbr ? count - 1 : 0; i < count; i++) out->length[i]= (u16)last;
 if(out) out->bodyoff= (int)(q - packet);
 return count * samples;
}
struct prefix {
 struct coder r;
 int bands, channels, lm, trans, intra, spread, silent, pitch, gain, tap, trim, tf[m], boost[m], delta[2][m];
};
static const u8 prob[4][2][m][2]= {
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
static int gaindelta(struct coder *s, int room, const u8 p[2]) {
 if(room < 15) {
  if(room < 1) return -1;
  if(room == 1) return -readbit(s, 1);
  unsigned x= slot(s, 4);
  if(x < 2) {
   advance(s, 0, 2, 4);
   return 0;
  }
  advance(s, x, x + 1, 4);
  return x == 2 ? -1 : 1;
 }
 unsigned z= p[0] * 128u, d= p[1] * 64u, code= slot(s, 32768);
 if(code < z) {
  advance(s, 0, z, 32768);
  return 0;
 }
 unsigned a= z, f= ((32736 - z) * (16384 - d) >> 15) + 1;
 int k= 1;
 while(code >= a + 2 * f) {
  a+= 2 * f;
  f= ((2 * (f - 1) * d) >> 15) + 1;
  k++;
 }
 unsigned pos= code >= a + f;
 a+= pos * f;
 advance(s, a, a + f < 32768 ? a + f : 32768, 32768);
 return pos ? k : -k;
}
static int icdf(struct coder *s, const u8 *pdf, unsigned total) {
 unsigned x= slot(s, total), i= 0, a= 0;
 while(x >= total - pdf[i]) {
  a= total - pdf[i];
  i++;
 }
 advance(s, a, total - pdf[i], total);
 return (int)i;
}
static const u8 longcap[8][m]= {
{224, 224, 224, 224, 224, 224, 224, 224, 160, 160, 160, 160, 185, 185, 185, 178, 178, 168, 134, 61, 37},
{224, 224, 224, 224, 224, 224, 224, 224, 240, 240, 240, 240, 207, 207, 207, 198, 198, 183, 144, 66, 40},
{160, 160, 160, 160, 160, 160, 160, 160, 185, 185, 185, 185, 193, 193, 193, 183, 183, 172, 138, 64, 38},
{240, 240, 240, 240, 240, 240, 240, 240, 207, 207, 207, 207, 204, 204, 204, 193, 193, 180, 143, 66, 40},
{185, 185, 185, 185, 185, 185, 185, 185, 193, 193, 193, 193, 193, 193, 193, 183, 183, 172, 138, 65, 39},
{207, 207, 207, 207, 207, 207, 207, 207, 204, 204, 204, 204, 201, 201, 201, 188, 188, 176, 141, 66, 40},
{193, 193, 193, 193, 193, 193, 193, 193, 193, 193, 193, 193, 194, 194, 194, 184, 184, 173, 139, 65, 39},
{204, 204, 204, 204, 204, 204, 204, 204, 201, 201, 201, 201, 198, 198, 198, 187, 187, 175, 140, 66, 40},
};
static void readpre(const u8 *data, int len, struct prefix *p, int bands, int channels, int lm) {
 static const u8 tap[]= {2, 1, 0}, spread[]= {25, 23, 2, 0}, trim[]= {126, 124, 119, 109, 87, 41, 19, 9, 4, 2, 0};
 static const i8 mode[4][8]= {{0, -1, 0, -1, 0, -1, 0, -1}, {0, -1, 0, -2, 1, 0, 1, -1}, {0, -2, 0, -3, 2, 0, 1, -1}, {0, -2, 0, -3, 3, 0, 1, -1}};
 const i8 *tf= mode[lm];
 *p= (struct prefix){.r= {.source= data, .size= len, .used= 9, .r= 128}, .bands= bands, .channels= channels, .lm= lm};
 struct coder *r= &p->r;
 r->hold= readbyte(r);
 r->lo= 127u - ((unsigned)r->hold >> 1);
 widen(r);
 int budget= 8 * len;
 p->silent= tell(r) >= budget || (tell(r) == 1 && readbit(r, 15));
 if(p->silent) r->used+= budget - tell(r);
 if(tell(r) + 16 <= budget && readbit(r, 1)) {
  int octave= (int)readint(r, 6);
  p->pitch= (16 << octave) + (int)readraw(r, 4 + octave) - 1;
  p->gain= 1 + (int)readraw(r, 3);
  if(tell(r) + 2 <= budget) p->tap= icdf(r, tap, 4);
 }
 if(lm && tell(r) + 3 <= budget) p->trans= readbit(r, 3);
 if(tell(r) + 3 <= budget) p->intra= readbit(r, 3);
 for(int j= 0; j < bands; j++)
  for(int c= 0; c < channels; c++) p->delta[c][j]= gaindelta(r, budget - tell(r), prob[lm][p->intra][j]);
 int lp= p->trans ? 2 : 4, res= lm && tell(r) + lp + 1 <= budget, curr= 0, changed= 0, i= 4 * p->trans;
 for(int j= 0; j < bands; j++) {
  if(tell(r) + lp <= budget - res) {
   curr^= readbit(r, lp);
   changed|= curr;
  }
  p->tf[j]= curr;
  lp= p->trans ? 4 : 5;
 }
 if(res && tf[i + changed] != tf[i + 2 + changed]) i+= 2 * readbit(r, 1);
 for(int j= 0; j < bands; j++) p->tf[j]= tf[i + p->tf[j]];
 p->spread= tell(r) + 4 <= budget ? icdf(r, spread, 32) : 2;
 int left= 8 * budget, logp= 6;
 for(int j= 0; j < bands; j++) {
  int width= (channels * cwidth(j)) << lm, step= min(8 * width, max(48, width));
  int limit= width * (longcap[2 * lm + channels - 1][j] + 64) / 4;
  lp= logp;
  while(tellq(r) + 8 * lp < left && p->boost[j] < limit && readbit(r, lp)) {
   p->boost[j]+= step;
   left-= step;
   lp= 1;
  }
  if(p->boost[j]) logp= max(2, logp - 1);
 }
 p->trim= tellq(r) + 48 <= left ? icdf(r, trim, 128) : 5;
}
struct longplan {
 struct plan band;
 int intensity, dual, anti;
};
typedef int index8 simd(32);
typedef u8 byte8 simd(8);
static const index8 lanes= {0, 1, 2, 3, 4, 5, 6, 7};
static index8 choose(index8 yes, index8 a, index8 b) { return (a & yes) | (b & ~yes); }
static float dot(const float *x, const float *y, int n) {
 f8 sum= {};
 for(int i= 0; i < n; i+= 8) sum+= (f8)((index8)(load8(x + i) * load8(y + i)) & (lanes + i < n));
 return sum8(sum);
}
union perband {
 index8 row[3];
 int at[24];
};
struct limits { union perband size, shift, cap, over, boost; };
static void curvebits(const struct limits *l, int i, union perband *v) {
 for(int k= 0; k < 3; k++) {
  index8 t= l->cap.row[k];
  if(i < 11) {
   byte8 c;
   __builtin_memcpy_inline(&c, curve[i] + 8 * k, sizeof c);
   t= l->size.row[k] * vconv(c, index8) >> 2;
  }
  const index8 full= t + l->shift.row[k];
  v->row[k]= full & (t > 0) & (full > 0);
  if(i) v->row[k]+= l->boost.row[k];
 }
}
static int clip(const struct limits *l, const union perband *v, int floor, union perband *out) {
 index8 last= {}, sum= {};
 for(int k= 0; k < 3; k++) last= __builtin_elementwise_max(last, (lanes + 8 * k + 1) & (v->row[k] > l->over.row[k]));
 const int top= __builtin_reduce_max(last);
 for(int k= 0; k < 3; k++) {
  const index8 x= v->row[k];
  sum+= out->row[k]= choose(lanes + 8 * k < top, __builtin_elementwise_min(x, l->cap.row[k]), floor & (x >= floor));
 }
 return __builtin_reduce_add(sum);
}
static struct longplan splitbits(struct prefix *s, bool wantdual) {
 const bool writing= s->r.dst;
 static const u8 lf[m + 1]= {0, 8, 13, 16, 19, 21, 23, 24, 26, 27, 28, 29, 30, 31, 32, 32, 33, 34, 34, 35, 36, 36};
 struct longplan result= {};
 struct plan *p= &result.band;
 struct coder *r= &s->r;
 int bands= s->bands, ch= s->channels, lm= s->lm, unit= 1 << lm, floor= 8 * ch, total= max(0, r->size * 64 - tellq(r) - 1);
 if(s->trans && lm >= 2 && total >= (lm + 2) * 8) {
  result.anti= 1;
  total-= 8;
 }
 int skip= total >= 8 ? 8 : 0;
 total-= skip;
 int is= ch == 2 && total >= lf[bands] ? lf[bands] : 0;
 total-= is;
 int ds= is && total >= 8 ? 8 : 0;
 total-= ds;
 struct limits l= {};
 union perband base, rise, v, alloc;
 int start= 0;
 for(int j= 0; j < bands; j++) {
  int n= cwidth(j) * unit;
  l.size.at[j]= ch * n;
  l.shift.at[j]= ((l.size.at[j] * (s->trim - 5 - lm) * (bands - 1 - j) * 8) >> 6) - (n == 1 ? floor : 0);
  l.cap.at[j]= l.size.at[j] * (longcap[2 * lm + ch - 1][j] + 64) / 4;
  l.over.at[j]= max(floor, 3 * n / 2) - 1;
  l.boost.at[j]= s->boost[j];
  if(s->boost[j]) start= j;
 }
 int low= 0;
 for(int step= 4; step; step/= 4) {
  int fits= 0;
  for(int i= low + step; i < min(11, low + 4 * step); i+= step) {
   curvebits(&l, i, &v);
   fits+= clip(&l, &v, floor, &alloc) <= total;
  }
  low+= fits * step;
 }
 curvebits(&l, low, &base);
 curvebits(&l, low + 1, &rise);
 for(int k= 0; k < 3; k++) rise.row[k]= __builtin_elementwise_max(rise.row[k] - base.row[k], (index8){});
 int a= 0;
 for(int step= 16; step; step/= 4) {
  int fits= 0;
  for(int i= 1; i < 4; i++) {
   for(int k= 0; k < 3; k++) v.row[k]= base.row[k] + ((a + i * step) * rise.row[k] >> 6);
   fits+= clip(&l, &v, floor, &alloc) <= total;
  }
  a+= fits * step;
 }
 for(int k= 0; k < 3; k++) v.row[k]= base.row[k] + (a * rise.row[k] >> 6);
 int used= bands, sum= clip(&l, &v, floor, &alloc);
 for(; used > start + 1; used--) {
  int span= edge[used];
  int j= used - 1, left= total - sum, bulk= left / span, rem= left % span;
  int bits= alloc.at[j] + bulk * cwidth(j) + max(0, rem - edge[j]);
  if(bits > max(l.over.at[j], floor + 7)) {
   if(writing) {
    bit(r, 1, 1);
    break;
   }
   if(readbit(r, 1)) break;
   sum+= 8;
   bits-= 8;
  }
  sum-= alloc.at[j] + is;
  if(is) is= lf[j];
  alloc.at[j]= bits >= floor ? floor : 0;
  sum+= alloc.at[j] + is;
 }
 if(used == start + 1) total+= skip;
 if(is) {
  if(writing) {
   result.intensity= used;
   integer(r, (unsigned)used, (unsigned)(used + 1));
  } else result.intensity= (int)readint(r, (unsigned)(used + 1));
 }
 if(result.intensity <= 0) {
  total+= ds;
  ds= 0;
 }
 if(ds) {
  if(writing) {
   bit(r, wantdual, 1);
   result.dual= wantdual;
  } else result.dual= readbit(r, 1);
 }
 int span= edge[used];
 int left= total - sum, bulk= left / span, rem= left % span, c= 0;
 for(int j= 0; j < used; j++) {
  int w= cwidth(j), n= unit * w, t= min(rem, w);
  rem-= t;
  int offered= alloc.at[j] + bulk * w + t + c, shape= min(offered, l.cap.at[j]);
  int den= ch * n + (ch == 2 && n > 2 && !result.dual && j < result.intensity), log= den * (bandlogn[j] + 8 * lm), bias= log / 2 - 21 * den;
  if(n == 2) bias+= 2 * den;
  int f= 0, prio= 1;
  if(n == 1) shape= min(offered, floor);
  else {
   if(shape + bias < 16 * den) bias+= log / 4;
   else if(shape + bias < 24 * den) bias+= log / 8;
   f= min(8, min(shape >> (2 + ch), max(0, shape + bias + 4 * den) / (8 * den)));
   prio= f * 8 * den >= shape + bias;
  }
  int excess= offered - shape;
  shape-= floor * f;
  if(excess) {
   int extra= min(excess >> (2 + ch), 8 - f);
   f+= extra;
   prio= floor * extra >= excess - c;
   excess-= floor * extra;
  }
  p->fine[j]= f;
  p->prio[j]= prio;
  p->shape[j]= shape;
  c= excess;
 }
 for(int j= used; j < bands; j++) {
  p->fine[j]= alloc.at[j] / floor;
  p->prio[j]= alloc.at[j] < floor;
 }
 p->coded= used;
 p->balance= c;
 return result;
}
static const i16 cacheat[105]= {
-1,  -1,  -1,  -1,  -1,  -1,  -1,  -1,  0,   0,   0,   0,   41,  41,  41,  82,  82,  123, 164, 200, 222, 0,   0,   0,   0,   0,   0,   0,   0,   41,  41,  41,  41,  123, 123,
123, 164, 164, 240, 266, 283, 295, 41,  41,  41,  41,  41,  41,  41,  41,  123, 123, 123, 123, 240, 240, 240, 266, 266, 305, 318, 328, 336, 123, 123, 123, 123, 123, 123, 123,
123, 240, 240, 240, 240, 305, 305, 305, 318, 318, 343, 351, 358, 364, 240, 240, 240, 240, 240, 240, 240, 240, 305, 305, 305, 305, 343, 343, 343, 351, 351, 370, 376, 382, 387,
};
static const unsigned char bits50[392]= {
40,  7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,   7,
7,   7,   7,   7,   7,   40,  15,  23,  28,  31,  34,  36,  38,  39,  41,  42,  43,  44,  45,  46,  47,  47,  49,  50,  51,  52,  53,  54,  55,  55,  57,  58,  59,  60,  61,  62,
63,  63,  65,  66,  67,  68,  69,  70,  71,  71,  40,  20,  33,  41,  48,  53,  57,  61,  64,  66,  69,  71,  73,  75,  76,  78,  80,  82,  85,  87,  89,  91,  92,  94,  96,  98,
101, 103, 105, 107, 108, 110, 112, 114, 117, 119, 121, 123, 124, 126, 128, 40,  23,  39,  51,  60,  67,  73,  79,  83,  87,  91,  94,  97,  100, 102, 105, 107, 111, 115, 118, 121,
124, 126, 129, 131, 135, 139, 142, 145, 148, 150, 153, 155, 159, 163, 166, 169, 172, 174, 177, 179, 35,  28,  49,  65,  78,  89,  99,  107, 114, 120, 126, 132, 136, 141, 145, 149,
153, 159, 165, 171, 176, 180, 185, 189, 192, 199, 205, 211, 216, 220, 225, 229, 232, 239, 245, 251, 21,  33,  58,  79,  97,  112, 125, 137, 148, 157, 166, 174, 182, 189, 195, 201,
207, 217, 227, 235, 243, 251, 17,  35,  63,  86,  106, 123, 139, 152, 165, 177, 187, 197, 206, 214, 222, 230, 237, 250, 25,  31,  55,  75,  91,  105, 117, 128, 138, 146, 154, 161,
168, 174, 180, 185, 190, 200, 208, 215, 222, 229, 235, 240, 245, 255, 16,  36,  65,  89,  110, 128, 144, 159, 173, 185, 196, 207, 217, 226, 234, 242, 250, 11,  41,  74,  103, 128,
151, 172, 191, 209, 225, 241, 255, 9,   43,  79,  110, 138, 163, 186, 207, 227, 246, 12,  39,  71,  99,  123, 144, 164, 182, 198, 214, 228, 241, 253, 9,   44,  81,  113, 142, 168,
192, 214, 235, 255, 7,   49,  90,  127, 160, 191, 220, 247, 6,   51,  95,  134, 170, 203, 234, 7,   47,  87,  123, 155, 184, 212, 237, 6,   52,  97,  137, 174, 208, 240, 5,   57,
106, 151, 192, 231, 5,   59,  111, 158, 202, 243, 5,   55,  103, 147, 187, 224, 5,   60,  113, 161, 206, 248, 4,   65,  122, 175, 224, 4,   67,  127, 182, 234,
};
enum { plen= 176 };
static u32 pulserows[2168];
static u16 uoffset[plen + 1];
static u32 *urow(int n) { return pulserows + uoffset[n]; }
struct rot { float c, s; };
static struct rot rot[3][109];
static u8 cachemap[sizeof bits50], pulseq[23][257];
static i16 logtab[16384];
static int mulq(int a, int b) { return (16384 + a * b) >> 15; }
static int cosq(int a) {
 int y= (4096 + a * a) >> 13;
 return 32768 - y + mulq(y, -7651 + mulq(y, 8277 + mulq(-626, y)));
}
static float cosine(int a) { return (float)(a == 0 ? 32767 : a == 16384 ? 0 : cosq(a)) / 32768.f; }
static int logtan(int a, int b) {
 int x= bits((u32)a), y= bits((u32)b);
 a<<= 15 - x;
 b<<= 15 - y;
 return (x - y) * 2048 + mulq(a, 7932 + mulq(a, -2597)) - mulq(b, 7932 + mulq(b, -2597));
}
static void pulseinit(void) {
 unsigned rows= 0;
 for(uz j= 0; j < sizeof bits50;) {
  const u8 *cache= bits50 + j;
  int hi= 1;
  for(int bits= 0; bits <= 256; bits++) {
   const int b= bits - 1;
   while(hi < cache[0] && cache[hi] < b) hi++;
   int lo= hi - 1;
   pulseq[rows][bits]= (u8)(b - (lo ? cache[lo] : -1) <= cache[hi] - b ? lo : hi);
  }
  cachemap[j]= (u8)rows++;
  j+= (uz)cache[0] + 1;
 }
}
static void pulsinit(void) {
 u8 limits[plen + 1]= {};
 unsigned used= 0;
 pulseinit();
 for(int h= 0; h <= 4; h++)
  for(int j= 0; j < m; j++) {
   int offset= cacheat[h * m + j];
   if(offset < 0 || cachemap[offset + 1]) continue;
   int n= (cwidth(j) << h) >> 1;
   limits[n]= (u8)max(limits[n], pulses[bits50[offset]]);
   for(int q= 1; q <= bits50[offset]; q++) {
    int k= pulses[q];
    if(2 * k >= n) break;
    cachemap[offset + q]= (u8)++used;
    for(int i= 0; i < 3; i++) {
     float g= (float)n / (float)(n + (15 - 5 * i) * k), t= .7853981633974483096f * g * g;
     rot[i][used]= (struct rot){(float)cos((double)t), (float)sin((double)t)};
    }
   }
  }
 unsigned width= 2, cells= 8;
 for(int n= plen; n >= 0; n--) {
  width= (unsigned)max((int)width, limits[n] + 2);
  limits[n]= (u8)width;
  uoffset[n]= (u16)cells;
  cells+= width;
 }
 for(int a= 64; a <= 16320; a++) logtab[a]= (i16)logtan(cosq(16384 - a), cosq(a));
 urow(0)[0]= 1;
 for(int w= 1; w <= plen; w++) {
  u32 *row= urow(w), *prev= urow(w - 1);
  for(int k= 1; k < limits[w]; k++) {
   u64 sum= (u64)prev[k] + prev[k - 1] + row[k - 1];
   row[k]= sum > u32max ? u32max : (u32)sum;
  }
 }
}
struct spec {
 struct coder *r;
 u32 *seed;
 int room, logn, band, tf, spread, lm;
};
static int anglvl(int b, int top, int den, int off) {
 int q= min(64, min((b + den * off) / den, b - top - 32));
 return q < 4 ? 1 : (((((const int[]){16384, 17866, 19483, 21247, 23170, 25267, 27554, 30048})[q & 7] >> (14 - (q >> 3))) + 1) & ~1);
}
static int angstep(int n, int a) { return a == 0 ? -16384 : a == 16384 ? 16384 : mulq((n - 1) << 7, logtab[a]); }
static int pulseidx(const u8 *cache, int b, int room) {
 int q= pulseq[cachemap[cache - bits50]][min(256, max(0, b))];
 while(q > 0 && cache[q] + 1 > room) q--;
 return q;
}
force int angle(struct spec *s, int n, int *b, int lm, int blocks, int stereo, int intensity, int *delta, int *inversion) {
 struct coder *r= s->r;
 int t= tellq(r), top= s->logn + lm * 8, n2= 2 * n - 1 - (stereo && n == 2), off= top / 2 - (stereo && n == 2 ? 16 : 4);
 int levels= stereo && intensity ? 1 : anglvl(*b, top, n2, off);
 int x= 0;
 if(levels == 1) {
  if(stereo && *b > 16 && s->room > 16) *inversion= readbit(r, 2);
 } else if(stereo && n > 2) {
  int h= levels / 2, m= 3 * (h + 1), total= m + h;
  int v= (int)slot(r, (unsigned)total);
  bool lower= v < m;
  x= lower ? v / 3 : h + 1 + v - m;
  int low= lower ? 3 * x : v;
  advance(r, (u32)low, (u32)(low + (lower ? 3 : 1)), (u32)total);
 } else if(stereo || blocks > 1) x= (int)readint(r, (unsigned)levels + 1);
 else {
  int h= levels / 2 + 1, total= h * h, v= (int)slot(r, (unsigned)total);
  int upper= v >= h * (h + 1) / 2;
  int y= upper ? total - 1 - v : v;
  int a= (int)((sqrtf((float)(8 * y + 1)) - 1.f) * .5f);
  int low= a * (a + 1) / 2;
  x= upper ? levels - a : a;
  if(upper) low= total - low - a - 1;
  advance(r, (u32)low, (u32)(low + a + 1), (u32)total);
 }
 int used= tellq(r) - t;
 *b-= used;
 s->room-= used;
 int a= x * 16384 / levels;
 *delta= angstep(n, a);
 return a;
}
static u32 randstep(u32 *seed) { return *seed= 1664525u * (*seed) + 1013904223u; }
static void normalize(float *x, int n, float gain) {
 float m= gain / sqrtf(1e-15f + dot(x, x, n));
 for(int i= 0; i < n; i++) x[i]*= m;
}
static void rotpass(float *x, int n, int step, float c, float s) {
 for(int pass= 0; pass < 2; pass++) {
  int i= pass ? n - 2 * step - 1 : 0, end= pass ? -1 : n - step, dir= pass ? -1 : 1;
  if(i < 0) continue;
  for(; i != end; i+= dir) {
   float a= x[i], b= x[i + step];
   x[i]= a * c - b * s;
   x[i + step]= b * c + a * s;
  }
 }
}
static void rotateone(float *x, int n, float c, float s) {
 if(n < 2) return;
 float a= x[0];
 for(int i= 0; i < n - 1; i++) {
  float b= x[i + 1];
  x[i]= a * c - b * s;
  a= a * s + b * c;
 }
 x[n - 1]= a;
 float b= x[n - 2];
 for(int i= n - 3; i >= 0; i--) {
  a= x[i];
  x[i + 1]= b * c + a * s;
  b= -b * s + a * c;
 }
 x[0]= b;
}
static void spin(float *x, int n, int b, int k, int spread, int offset) {
 if(2 * k >= n || !spread) return;
 offset= cachemap[offset];
 float c= rot[spread - 1][offset].c, s= rot[spread - 1][offset].s;
 int d= 0;
 if(n >= 8 * b) {
  d= 1;
  while((d * d + d) * b + (b >> 2) < n) d++;
 }
 n/= b;
 for(int i= 0; i < b; i++, x+= n) {
  if(d) rotpass(x, n, d, s, c);
  rotateone(x, n, c, s);
 }
}
struct leaf {
 float *x, gain;
 u32 code;
 int n, k, blocks, spread, turn, shift;
 float energy;
};
struct walk {
 float *x;
 const u16 *rows;
 u32 v;
 int k;
 float energy;
};
force void pulse(struct walk *l, int j) {
 typedef u32 code8 simd(32);
 typedef bool mask8 [[clang::ext_vector_type(8)]];
 const u32 *row= pulserows + l->rows[-j];
 const int k= l->k, neg= l->v >= row[k + 1];
 const u32 v= l->v - (neg ? row[k + 1] : 0);
 int a= k + 1;
 u8 under;
 do {
  code8 r;
  memcpy(&r, row + (a-= 8), sizeof r);
  const mask8 mask= vconv(r <= v, mask8);
  memcpy(&under, &mask, 1);
 } while(!under);
 a+= 31 - clz(under);
 l->v= v - row[a];
 const float y= (float)(neg ? a - k : k - a);
 l->x[j]= y;
 l->energy+= y * y;
 l->k= a;
}
static struct walk start(const struct leaf *l) { return (struct walk){l->x, uoffset + l->n, l->code, l->k, 0}; }
static float lastpair(const struct walk *l, int j) {
 const int k= l->k, neg= l->v > 2 * (unsigned)k;
 const u32 v= l->v - (neg ? 2 * (unsigned)k + 1 : 0);
 const int a= (int)(v + 1) / 2, y= k - a;
 l->x[j]= (float)(neg ? -y : y);
 l->x[j + 1]= (float)(v & 1 ? a : -a);
 return l->energy + (float)(y * y + a * a);
}
static void shape(struct leaf *left, struct leaf *right) {
 struct walk a= start(left), b= start(right);
 int i= 0, j;
 for(; i < min(left->n, right->n) - 2; i++) {
  pulse(&a, i);
  pulse(&b, i);
 }
 for(j= i; j < left->n - 2; j++) pulse(&a, j);
 for(; i < right->n - 2; i++) pulse(&b, i);
 left->energy= lastpair(&a, j);
 right->energy= lastpair(&b, i);
}
static float few(float *x, int n, int k, u32 v) {
 memset(x, 0, (uz)n * sizeof *x);
 if(k == 1) {
  bool lower= v < (unsigned)n;
  x[lower ? v : 2 * (unsigned)n - 1 - v]= lower ? 1.f : -1.f;
  return 1;
 }
 unsigned square= (unsigned)n * (unsigned)n;
 int neg= v >= square;
 unsigned q= neg ? v - square : square - v - 1;
 unsigned m= (unsigned)sqrtf((float)q) + 1;
 unsigned d= (unsigned)n - m, r= v - (square - m * m);
 if(neg) r-= 2 * m * (m - 1) + 1;
 if(!r) {
  x[d]= neg ? -2.f : 2.f;
  return 4;
 }
 x[d]= neg ? -1.f : 1.f;
 unsigned z= r - 1;
 if(z < m - 1) x[d + 1 + z]= 1.f;
 else x[d + 2 * m - 2 - z]= -1.f;
 return 2;
}
static unsigned endleaf(const struct leaf *l) {
 float *x= l->x;
 const int n= l->n, blocks= l->blocks;
 unsigned cm= blocks == 1;
 if(blocks > 1)
  for(int j= 0, w= n / blocks; j < blocks; j++) {
   int any= 0;
   for(int i= 0; i < w; i++) any|= x[j * w + i] != 0;
   cm|= (unsigned)any << j;
  }
 float scale= l->gain / sqrtf(l->energy + 1e-15f);
 for(int i= 0; i < n; i++) x[i]*= scale;
 spin(x, n, blocks, l->k, l->spread, l->turn);
 return cm << l->shift;
}
struct leaves {
 unsigned cm;
 int count;
 struct leaf leaf[32];
};
static unsigned endleaves(struct leaves *s) {
 unsigned cm= s->cm;
 float spare[2];
 if(s->count & 1) s->leaf[s->count]= (struct leaf){.x= spare, .n= 2};
 for(int j= 0; j < s->count; j+= 2) shape(s->leaf + j, s->leaf + j + 1);
 for(int j= 0; j < s->count; j++) cm|= endleaf(s->leaf + j);
 return cm;
}
static void part(struct spec *s, struct leaves *out, float *x, const float *fold, int n, int b, int blocks, int lm, float g, unsigned fill, int shift) {
 const u8 *cache= bits50 + cacheat[(lm + 1) * m + s->band];
 if(lm != -1 && n > 2 && b > cache[cache[0]] + 12) {
  int inv= 0, d, a= angle(s, n / 2, &b, lm - 1, blocks, 0, 0, &d, &inv);
  if(blocks > 1 && (a & 16383)) {
   if(a > 8192) d-= d >> (5 - lm);
   else d= min(0, d + ((n / 2) * 8 >> (6 - lm)));
  }
  int m= max(0, min(b, (b - d) / 2)), side= b - m, prev= s->room, half= n / 2, b0= blocks;
  if(blocks == 1) fill|= fill << 1;
  blocks= (blocks + 1) / 2;
  if(!a) fill&= (1u << blocks) - 1;
  else if(a == 16384) fill&= ((1u << blocks) - 1) << blocks;
  float g0= g * cosine(a), g1= g * cosine(16384 - a);
  const float *f1= fold ? fold + half : nullptr;
  if(m >= side) {
   part(s, out, x, fold, half, m, blocks, lm - 1, g0, fill, shift);
   int rebate= m - (prev - s->room) - 24;
   part(s, out, x + half, f1, half, side + (a && rebate > 0 ? rebate : 0), blocks, lm - 1, g1, fill >> blocks, shift + b0 / 2);
  } else {
   part(s, out, x + half, f1, half, side, blocks, lm - 1, g1, fill >> blocks, shift + b0 / 2);
   int rebate= side - (prev - s->room) - 24;
   part(s, out, x, fold, half, m + (a != 16384 && rebate > 0 ? rebate : 0), blocks, lm - 1, g0, fill, shift);
  }
  return;
 }
 int q= pulseidx(cache, b, s->room);
 if(q) {
  int k= pulses[q];
  u32 v= urow(n)[k] + urow(n)[k + 1];
  u32 code= readint(s->r, v);
  s->room-= cache[q] + 1;
  struct leaf leaf= {x, g, code, n, k, blocks, s->spread, (int)(cache - bits50) + q, shift, 0};
  if(k <= 2 && n > 2) {
   leaf.energy= few(x, n, k, code);
   out->cm|= endleaf(&leaf);
  } else out->leaf[out->count++]= leaf;
  return;
 }
 unsigned full= (1u << blocks) - 1;
 fill&= full;
 if(!fill) {
  memset(x, 0, (uz)n * sizeof *x);
  return;
 }
 for(int k= 0; k < n; k++) {
  u32 r= randstep(s->seed);
  if(fold) x[k]= fold[k] + ((r & 0x8000) ? 1.f / 256 : -1.f / 256);
  else x[k]= (float)((i32)r >> 20);
 }
 normalize(x, n, g);
 out->cm|= (fold ? fill : full) << shift;
}
static void haar(float *x, int n, int stride) {
 for(int j= 0; j < n / 2; j++)
  for(int i= 0; i < stride; i++) {
   int k= 2 * j * stride + i;
   float a= .70710678f * x[k], b= .70710678f * x[k + stride];
   x[k]= a + b;
   x[k + stride]= a - b;
  }
}
static void layout(float *x, const float *src, int n, int count, int had, int unweave) {
 static const u8 order[]= {1, 0, 3, 0, 2, 1, 7, 0, 4, 3, 6, 1, 5, 2, 15, 0, 8, 7, 12, 3, 11, 4, 14, 1, 9, 6, 13, 2, 10, 5};
 float a[plen], *dst= x == src ? a : x;
 for(int i= 0; i < count; i++) {
  int p= had ? order[count - 2 + i] : i;
  for(int j= 0; j < n; j++)
   if(unweave) dst[p * n + j]= src[j * count + i];
   else dst[j * count + i]= src[p * n + j];
 }
 if(dst == a) memcpy(x, a, (uz)n * (uz)count * sizeof *x);
}
static void enter(struct spec *s, struct leaves *out, float *x, const float *fold, int n, int b, int blocks, float g, unsigned fill, int shift) {
 static const u8 zip[]= {0, 1, 1, 1, 2, 3, 3, 3, 2, 3, 3, 3, 2, 3, 3, 3};
 if(n == 1) {
  int bit= s->room >= 8 ? (int)readraw(s->r, 1) : 0;
  if(s->room >= 8) s->room-= 8;
  *x= bit ? -1.f : 1.f;
  out->cm|= 1u << shift;
  return;
 }
 int tf= s->tf, w= n / blocks, recombine= max(0, tf), had= blocks == 1;
 float low[plen];
 if(fold && (recombine || (!(w & 1) && tf < 0))) {
  memcpy(low, fold, (uz)n * sizeof *fold);
  fold= low;
 }
 for(int j= 0; j < recombine; j++) {
  if(fold) haar(low, n >> j, 1 << j);
  fill= (unsigned)(zip[fill & 15] | zip[fill >> 4] << 2);
 }
 blocks>>= recombine;
 w<<= recombine;
 for(; tf < 0 && !(w & 1); tf++) {
  if(fold) haar(low, w, blocks);
  fill|= fill << blocks;
  blocks*= 2;
  w/= 2;
 }
 if(fold && blocks > 1) {
  layout(low, fold, w >> recombine, blocks << recombine, had, 1);
  fold= low;
 }
 part(s, out, x, fold, n, b, blocks, s->lm, g, fill, shift);
}
static unsigned leave(int tf, float *x, float *stored, int n, int blocks, unsigned cm) {
 static const u8 unzip[]= {0, 3, 12, 15, 48, 51, 60, 63, 192, 195, 204, 207, 240, 243, 252, 255};
 const int recombine= max(0, tf), had= blocks == 1;
 int w= n / blocks << recombine, divide= 0;
 blocks>>= recombine;
 for(; divide < -tf && !(w & 1); divide++) {
  blocks*= 2;
  w/= 2;
 }
 if(blocks > 1) layout(x, x, w >> recombine, blocks << recombine, had, 0);
 for(int j= 0; j < divide; j++) {
  blocks/= 2;
  w*= 2;
  cm|= cm >> blocks;
  haar(x, w, blocks);
 }
 for(int j= 0; j < recombine; j++) {
  cm= unzip[cm];
  haar(x, n >> j, 1 << j);
 }
 blocks<<= recombine;
 if(stored) {
  float gain= sqrtf((float)n);
  for(int j= 0; j < n; j++) stored[j]= gain * x[j];
 }
 return cm & ((1u << blocks) - 1);
}
static unsigned band(struct spec *s, float *x, const float *fold, float *stored, int n, int b, int blocks, unsigned fill) {
 struct leaves out;
 out.count= 0;
 out.cm= 0;
 enter(s, &out, x, fold, n, b, blocks, 1.f, fill, 0);
 return leave(s->tf, x, stored, n, blocks, endleaves(&out));
}
static unsigned stereo(struct spec *s, float *x, float *y, const float *fold, float *stored, int n, int b, int blocks, int intensity, unsigned fill) {
 if(n == 1) {
  unsigned cm= band(s, x, fold, stored, n, b, blocks, fill);
  return cm | band(s, y, nullptr, nullptr, n, b, blocks, fill);
 }
 int inv= 0, d, a= angle(s, n, &b, s->lm, blocks, 1, intensity, &d, &inv);
 int m= max(0, min(b, (b - d) / 2)), side= b - m, prev= s->room;
 float g0= cosine(a), g1= cosine(16384 - a);
 if(n == 2) {
  const int skip= a != 0 && a != 16384 ? 8 : 0;
  float sign= 1;
  s->room-= skip;
  if(skip && readraw(s->r, 1)) sign= -1;
  float *x2= a > 8192 ? y : x, *y2= a > 8192 ? x : y;
  unsigned mask= band(s, x2, fold, stored, n, b - skip, blocks, fill);
  y2[0]= -sign * x2[1];
  y2[1]= sign * x2[0];
  for(int k= 0; k < 2; k++) {
   float mid= g0 * x[k], sid= g1 * y[k];
   x[k]= mid - sid;
   y[k]= mid + sid;
   if(inv) y[k]= -y[k];
  }
  return mask;
 }
 struct leaves out;
 out.count= 0;
 out.cm= 0;
 if(a == 16384) fill= 0;
 if(m >= side) {
  enter(s, &out, x, fold, n, m, blocks, 1.f, fill, 0);
  int rebate= m - (prev - s->room) - 24;
  if(a) enter(s, &out, y, nullptr, n, side + max(0, rebate), blocks, g1, 0, 16);
  else memset(y, 0, (uz)n * sizeof *y);
 } else {
  enter(s, &out, y, nullptr, n, side, blocks, g1, 0, 16);
  int rebate= side - (prev - s->room) - 24;
  enter(s, &out, x, fold, n, m + (a != 16384 && rebate > 0 ? rebate : 0), blocks, 1.f, fill, 0);
 }
 unsigned mask= endleaves(&out), cm= leave(s->tf, x, stored, n, blocks, mask & 65535);
 float xy= 0, yy= 0;
 if(a) {
  cm|= leave(s->tf, y, nullptr, n, blocks, mask >> 16);
  xy= dot(x, y, n);
  yy= dot(y, y, n);
 }
 float el= g0 * g0 + yy - 2 * g0 * xy, er= g0 * g0 + yy + 2 * g0 * xy;
 if(el < .0006f || er < .0006f) memcpy(y, x, (uz)n * sizeof *x);
 else {
  float l= 1 / sqrtf(el), r= 1 / sqrtf(er);
  for(int k= 0; k < n; k++) {
   float v= g0 * x[k];
   x[k]= l * (v - y[k]);
   y[k]= r * (v + y[k]);
  }
 }
 if(inv)
  for(int k= 0; k < n; k++) y[k]= -y[k];
 return cm;
}
static void readspec(struct prefix *p, const struct longplan *pl, float x[2][960], struct nospec *state) {
 float (*e)[m]= state->e, (*e1)[m]= state->e1, (*e2)[m]= state->e2;
 u32 *seed= &state->seed;
 const struct plan *v= &pl->band;
 struct coder *r= &p->r;
 int budget= r->size * 8, bands= p->bands, ch= p->channels, lm= p->lm, unit= 1 << lm;
 float coef= (float)(p->intra ? 0 : ((const int[]){29440, 26112, 21248, 16384})[lm]) / 32768.f,
       beta= (float)(p->intra ? 4915 : ((const int[]){30147, 22282, 12124, 6554})[lm]) / 32768.f;
 if(ch == 1)
  for(int j= 0; j < bands; j++) e[0][j]= fmaxf(e[0][j], e[1][j]);
 for(int c= 0; c < ch; c++) {
  float prev= 0;
  for(int j= 0; j < bands; j++) {
   float d= (float)p->delta[c][j];
   e[c][j]= coef * fmaxf(-9, e[c][j]) + prev + d;
   prev+= d - beta * d;
  }
 }
 for(int j= 0; j < bands; j++)
  if(v->fine[j] && tell(r) + ch * v->fine[j] <= budget)
   for(int c= 0; c < ch; c++) e[c][j]+= ((float)readraw(r, v->fine[j]) + .5f) / (float)(1 << v->fine[j]) - .5f;
 int dual= pl->dual, bal= v->balance, blocks= p->trans ? unit : 1, update= 1, low= 0;
 float norm[2][800];
 unsigned cm[2][m]= {};
 for(int j= 0; j < bands; j++) {
  int t= tellq(r), n= unit * cwidth(j), base= unit * edge[j];
  if(j > 0) bal-= t;
  if((base >= n || j == 1) && (update || !low)) low= j;
  struct spec s= {r, seed, budget * 8 - 8 * pl->anti - t - 1, bandlogn[j], j, p->tf[j], p->spread, lm};
  int b= j < v->coded ? max(0, min(16383, min(s.room + 1, v->shape[j] + bal / min(3, v->coded - j)))) : 0;
  int f= -1;
  unsigned left= (1u << blocks) - 1, right= left;
  if(low && (p->spread != 3 || blocks > 1 || s.tf < 0)) {
   f= max(0, unit * edge[low] - n);
   int l= low - 1;
   while(unit * edge[l] > f) l--;
   int stop= low - 1;
   do stop++;
   while(stop < j && unit * edge[stop] < f + n);
   left= right= 0;
   do {
    left|= cm[0][l];
    right|= cm[1][l];
   } while(++l < stop);
  }
  if(j == pl->intensity && dual) {
   dual= 0;
   for(int k= 0; k < base; k++) norm[0][k]= .5f * (norm[0][k] + norm[1][k]);
  }
  if(dual) {
   cm[0][j]= band(&s, x[0] + base, f < 0 ? nullptr : norm[0] + f, norm[0] + base, n, b / 2, blocks, left);
   cm[1][j]= band(&s, x[1] + base, f < 0 ? nullptr : norm[1] + f, norm[1] + base, n, b / 2, blocks, right);
  } else if(ch == 1) cm[0][j]= cm[1][j]= band(&s, x[0] + base, f < 0 ? nullptr : norm[0] + f, norm[0] + base, n, b, blocks, left);
  else cm[0][j]= cm[1][j]= stereo(&s, x[0] + base, x[1] + base, f < 0 ? nullptr : norm[0] + f, norm[0] + base, n, b, blocks, j >= pl->intensity, left | right);
  bal+= v->shape[j] + t;
  update= b > 8 * n;
 }
 int anti= pl->anti && (int)readraw(r, 1);
 int left= budget - tell(r);
 for(int i= 0; i < 2; i++)
  for(int j= 0; j < bands && left >= ch; j++)
   if(v->prio[j] == i && v->fine[j] < 8) {
    for(int c= 0; c < ch; c++) e[c][j]+= ((float)readraw(r, 1) - .5f) / (float)(1 << (v->fine[j] + 1));
    left-= ch;
   }
 if(anti) {
  for(int j= 0; j < bands; j++) {
   int w= cwidth(j), n= unit * w, depth= (1 + v->shape[j]) / w / unit;
   float threshold= .5f * exp2f(-.125f * (float)depth);
   for(int c= 0; c < ch; c++) {
    unsigned mask= cm[c][j];
    if(mask == (1u << unit) - 1) continue;
    float a1= e1[c][j], a2= e2[c][j];
    if(ch == 1) {
     a1= fmaxf(a1, e1[1][j]);
     a2= fmaxf(a2, e2[1][j]);
    }
    float diff= fmaxf(0, e[c][j] - fminf(a1, a2));
    float gain= fminf(threshold, (lm == 3 ? 2.82842712f : 2.f) * exp2f(-diff)) / sqrtf((float)n);
    float *a= x[c] + edge[j] * unit;
    for(int k= 0; k < unit; k++)
     if(!(mask & (1u << k)))
      for(int z= 0; z < w; z++) a[z * unit + k]= (randstep(seed) & 0x8000u) ? gain : -gain;
    normalize(a, n, 1.f);
   }
  }
 }
 if(ch == 1) memcpy(e[1], e[0], (uz)bands * sizeof(float));
 for(int c= 0; c < 2; c++) {
  if(p->silent)
   for(int j= 0; j < bands; j++) e[c][j]= -28.f;
  if(p->trans)
   for(int j= 0; j < bands; j++) e1[c][j]= fminf(e1[c][j], e[c][j]);
  else {
   memcpy(e2[c], e1[c], (uz)bands * sizeof(float));
   memcpy(e1[c], e[c], (uz)bands * sizeof(float));
  }
  for(int j= bands; j < m; j++) {
   e[c][j]= 0;
   e1[c][j]= e2[c][j]= -28;
  }
 }
 *seed= r->r;
}
static f8 filter(const float *x, struct celtflt f) {
 static const float a[3][3]= {{.306640625f, .217041015625f, .129638671875f}, {.4638671875f, .26806640625f, 0.f}, {.7998046875f, .10009765625f, 0.f}};
 if(!f.gain) return (f8){};
 const float *h= a[f.tap];
 f8 v[5];
 x-= max(f.pitch, 15) + 2;
 for(int k= 0; k < 5; k++) v[k]= load8(x + k);
 return ((float)f.gain * .09375f) * (h[0] * v[2] + h[1] * (v[1] + v[3]) + h[2] * (v[0] + v[4]));
}
static void celtframe(struct nocelt *st, const u8 *payload, int n, float *pcm, int bands, int ch, int lm) {
 struct prefix p;
 readpre(payload, n, &p, bands, ch, lm);
 struct longplan plan= splitbits(&p, false);
 float x[2][960];
 readspec(&p, &plan, x, &st->spectrum);
 struct celtflt next= {p.pitch, p.gain, p.tap};
 int blocks= 1 << lm, frames= 120 * blocks, filled= edge[bands] * blocks;
 const bool filtered= st->previous.gain || st->filter.gain || next.gain;
 const uz keep= countof(st->history[0]) - (uz)frames;
 float warped[960];
 for(int c= 0; c < 2; c++) {
  if(c < ch) {
   for(int j= 0; j < bands; j++) {
    const float gain= p.silent ? 0 : exp2f(fminf(32.f, st->spectrum.e[c][j] + (float)normen[j] / 16.f)) / 32768.f;
    for(int i= edge[j] * blocks; i < edge[j + 1] * blocks; i++) x[c][i]*= gain;
   }
   memset(x[c] + filled, 0, (uz)(frames - filled) * sizeof *x[c]);
   if(p.trans)
    for(int k= 0; k < blocks; k++) {
     float block[120];
     for(int i= 0; i < 120; i++) block[i]= x[c][blocks * i + k];
     dctrun(block, warped + 120 * k, 120);
    }
   else dctrun(x[c], warped, frames);
  }
  float buf[1024 + 960];
  float *history= st->history[c];
  float *y= filtered ? buf + 1024 : history + keep;
  if(filtered) memcpy(buf, history, sizeof st->history[c]);
  else memmove(history, history + frames, keep * sizeof *history);
  if(p.trans)
   for(int k= 0; k < blocks; k++) unmdct(warped + 120 * k, y + 120 * k, st->tail[c], 120);
  else unmdct(warped, y, st->tail[c], frames);
  if(filtered) {
   for(int i= 0; i < frames; i+= 8) {
    f8 mix;
    if(i < 2 * nosamples) {
     const bool first= i < nosamples;
     const f8 f= load8(mixw + (first ? i : i - nosamples));
     mix= (1.f - f) * filter(y + i, first ? st->previous : st->filter) + f * filter(y + i, first ? st->filter : next);
    } else mix= filter(y + i, next);
    store8(y + i, load8(y + i) + mix);
   }
   memcpy(history, buf + frames, sizeof st->history[c]);
  }
 }
 for(int i= 0; i < frames; i+= 8) {
  f8 y[2];
  for(int c= 0; c < 2; c++) {
   const f8 none= {}, fall= {.85f, .7225f, .614125f, .52200625f, .4437053125f, .377149515625f, .32057708828125f, .2724905250390625f};
   f8 v= load8(st->history[c] + keep + i);
   v+= fall[0] * shuf(none, v, 0, 8, 9, 10, 11, 12, 13, 14);
   v+= fall[1] * shuf(none, v, 0, 1, 8, 9, 10, 11, 12, 13);
   v+= fall[3] * shuf(none, v, 0, 1, 2, 3, 8, 9, 10, 11);
   y[c]= v + fall * st->last[c];
   st->last[c]= y[c][7];
  }
  store8(pcm + 2 * i, shuf(y[0], y[1], 0, 8, 1, 9, 2, 10, 3, 11));
  store8(pcm + 2 * i + 8, shuf(y[0], y[1], 4, 12, 5, 13, 6, 14, 7, 15));
 }
 st->previous= lm ? next : st->filter;
 st->filter= next;
}
static void celthead(struct nocelt *st, const u8 *packet, const struct nopacket *p, float *pcm) {
 const int ends[]= {13, 17, 19, 21};
 int bands= ends[(p->config - 16) / 4], lm= p->config & 3;
 const u8 *q= packet + p->bodyoff;
 for(int j= 0; j < p->frames; j++) {
  celtframe(st, q, p->length[j], pcm + 2 * p->samples * j, bands, p->channels, lm);
  q+= p->length[j];
 }
}
static void wbreset(struct nocelt *s) {
 memset(s, 0, sizeof *s);
 for(int c= 0; c < 2; c++)
  for(int j= 0; j < m; j++) s->spectrum.e1[c][j]= s->spectrum.e2[c][j]= -28.f;
}
[[gnu::noinline]] static void tomono(struct nocelt *s, const u8 *packet, const struct nopacket *parsed, float *output, int n) {
 float scratch[2 * 5760];
 celthead(s, packet, parsed, scratch);
 for(int i= 0; i < n; i++) output[i]= .5f * (scratch[2 * i] + scratch[2 * i + 1]);
}
static void wbdec48(struct nocelt *s, const u8 *packet, const struct nopacket *p, float *output, int channels) {
 const int n= p->frames * p->samples;
 if(p->length[0] <= 1) {
  memset(output, 0, (uz)(n * channels) * sizeof *output);
  return;
 }
 if(channels == 2) celthead(s, packet, p, output);
 else tomono(s, packet, p, output, n);
}
static int coarse(struct coder *r, int gain, int room, const u8 p[2]) {
 if(room < 15) {
  if(room < 1) return -1;
  if(room == 1) {
   int x= gain < 0;
   bit(r, x, 1);
   return -x;
  }
  gain= max(-1, min(1, gain));
  unsigned i= gain < 0 ? 2 : gain > 0 ? 3 : 0;
  symbol(r, i, i + (gain ? 1 : 2), 4);
  return gain;
 }
 const unsigned z= p[0] * 128u, d= p[1] * 64u;
 if(!gain) {
  symbol(r, 0, z, 32768);
  return 0;
 }
 unsigned a= z, f= ((32736 - z) * (16384 - d) >> 15) + 1;
 int limit= abs(gain);
 unsigned pos= gain > 0;
 for(int k= 1;; k++) {
  if(k == limit || a + 2 * f >= 32768) {
   if(a + pos * f >= 32768) pos= 0;
   a+= pos * f;
   symbol(r, a, a + f < 32768 ? a + f : 32768, 32768);
   return pos ? k : -k;
  }
  a+= 2 * f;
  f= ((2 * (f - 1) * d) >> 15) + 1;
 }
}
union scores {
 f8 row[11];
 float at[88];
};
union counts {
 index8 row[11];
 int at[88];
};
static f8 rank(f8 size, index8 y, bool over) {
 const f8 count= vconv(y, f8);
 return over ? (count - .5f) / size : size / (count + .5f);
}
static int argmax(const f8 *score, int rows) {
 index8 best= (index8)score[0], at= lanes;
 for(int i= 1; i < rows; i++) {
  const index8 v= (index8)score[i], up= v > best;
  best= choose(up, v, best);
  at= choose(up, lanes + 8 * i, at);
 }
 return __builtin_reduce_min(at | ((best != __builtin_reduce_max(best)) & 127));
}
force void putvector(struct coder *r, const float *x, int n, int k, u32 total, int rows) {
 union scores size, score;
 union counts y;
 f8 all= {};
 for(int i= 0; i < rows; i++) all+= size.row[i]= (f8)((index8)load8(x + 8 * i) & 0x7fffffff & (lanes + 8 * i < n));
 const float l1= sum8(all), scale= l1 > 1e-15f ? ((float)k + .8f * (float)(rows - 1)) / l1 : 0;
 int left= k;
 for(int i= 0; i < rows; i++) {
  y.row[i]= vconv(size.row[i] * scale + .5f, index8);
  left-= __builtin_reduce_add(y.row[i]);
 }
 if(l1 == 0.f) {
  y.at[0]= k;
  left= 0;
 }
 const bool over= left < 0;
 const int step= over ? -1 : 1;
 for(int i= 0; i < rows; i++) score.row[i]= rank(size.row[i], y.row[i], over);
 for(; left; left-= step) {
  const int best= argmax(score.row, rows), i= best / 8;
  y.row[i]-= (lanes == best % 8) * step;
  score.row[i]= rank(size.row[i], y.row[i], over);
 }
 union counts minus;
 for(int i= 0; i < rows; i++) minus.row[i]= (load8(x + 8 * i) < 0.f) & (y.row[i] > 0);
 int last= y.at[n - 1];
 u32 idx= minus.at[n - 1] & 1;
 for(int j= n - 2; j >= 0; j--) {
  const u32 *row= urow(n - j);
  idx+= row[last];
  last+= y.at[j];
  idx+= row[(last + 1) & minus.at[j]];
 }
 integer(r, idx, total);
}
static float angleof(float a, float b) {
 const float hi= fmaxf(a, b), lo= fminf(a, b);
 if(hi <= 1e-20f) return 0;
 const float zz= lo / hi;
 const float ang= .6366197724f * sqrtf(zz) * (1.f + zz * (-.3328895f + zz * (.1938925f + zz * (-.1173503f + zz * .0411121f))));
 return b > a ? 1.f - ang : ang;
}
static void writelm2(struct spec *, const float *, int, int, int);
static inline void putsplit(struct spec *s, const float *x, const float *y, int n, int b, int lm, int a) {
 const int mid= max(0, min(b, (b - angstep(n, a)) / 2)), side= b - mid, prev= s->room;
 const bool midfirst= mid >= side;
 const int first= midfirst ? mid : side, second= midfirst ? side : mid;
 writelm2(s, midfirst ? x : y, n, first, lm);
 const int rebate= first - (prev - s->room) - 24;
 writelm2(s, midfirst ? y : x, n, second + (a != (midfirst ? 0 : 16384) && rebate > 0 ? rebate : 0), lm);
}
static void writelm2(struct spec *s, const float *x, int n, int b, int lm) {
 const u8 *cache= bits50 + cacheat[(lm + 1) * m + s->band];
 if(lm != -1 && n > 2 && b > cache[cache[0]] + 12) {
  const int half= n / 2;
  int top= s->logn + (lm - 1) * 8;
  int lev= anglvl(b, top, 2 * half - 1, top / 2 - 4), t= tellq(s->r), theta= 0;
  if(lev > 1) {
   theta= max(0, min(lev, (int)rintf((float)lev * angleof(dot(x, x, half), dot(x + half, x + half, half)))));
   int h= lev / 2 + 1, tot= h * h, y= min(theta, lev - theta), lo= y * (y + 1) / 2;
   if(theta >= h) lo= tot - lo - y - 1;
   symbol(s->r, (u32)lo, (u32)(lo + y + 1), (u32)tot);
  }
  int used= tellq(s->r) - t;
  b-= used;
  s->room-= used;
  putsplit(s, x, x + half, half, b, lm - 1, theta * 16384 / lev);
  return;
 }
 int q= pulseidx(cache, b, s->room);
 if(q) {
  int k= pulses[q];
  u32 v= urow(n)[k] + urow(n)[k + 1];
  if(n <= 8) putvector(s->r, x, n, k, v, 1);
  else if(n <= 16) putvector(s->r, x, n, k, v, 2);
  else putvector(s->r, x, n, k, v, (n + 7) / 8);
  s->room-= cache[q] + 1;
 }
}
static void putduo(struct spec *s, const float *left, const float *right, int n, int b, float l, float r) {
 const int top= s->logn + s->lm * 8;
 const int lev= anglvl(b, top, 2 * n - 1, top / 2 - 4), t= tellq(s->r);
 int theta= 0;
 float x[88], y[88];
 if(lev == 1) {
  if(b > 16 && s->room > 16) {
   const bool flip= dot(left, right, n) < 0;
   bit(s->r, flip, 2);
   if(flip) r= -r;
  }
  for(int i= 0; i < n; i+= 8) store8(x + i, l * load8(left + i) + r * load8(right + i));
 } else {
  f8 xx= {}, yy= {};
  for(int i= 0; i < n; i+= 8) {
   const f8 a= l * load8(left + i), z= r * load8(right + i);
   const f8 mid= (f8)((index8)(a + z) & (lanes + i < n)), side= (f8)((index8)(z - a) & (lanes + i < n));
   store8(x + i, mid);
   store8(y + i, side);
   xx+= mid * mid;
   yy+= side * side;
  }
  theta= max(0, min(lev, (int)rintf((float)lev * angleof(sum8(xx), sum8(yy)))));
  const int h= lev / 2, low= theta <= h ? 3 * theta : 3 * (h + 1) + theta - h - 1;
  symbol(s->r, (u32)low, (u32)(low + (theta <= h ? 3 : 1)), (u32)(4 * h + 3));
 }
 int used= tellq(s->r) - t;
 b-= used;
 s->room-= used;
 putsplit(s, x, y, n, b, s->lm, theta * 16384 / lev);
}
static void scanlm2(struct nostate *s, const float *in, float x[2][480]) {
 float a[2][480];
 f8 last= {0, 0, 0, 0, 0, 0, s->channel[0].z, s->channel[1].z};
 for(int i= 0; i < 960; i+= 16) {
  const f8 y= load8(in + i), z= load8(in + i + 8);
  const f8 u= y - .85f * shuf(last, y, 6, 7, 8, 9, 10, 11, 12, 13), v= z - .85f * shuf(y, z, 6, 7, 8, 9, 10, 11, 12, 13);
  store8(a[0] + i / 2, shuf(u, v, 0, 2, 4, 6, 8, 10, 12, 14));
  store8(a[1] + i / 2, shuf(u, v, 1, 3, 5, 7, 9, 11, 13, 15));
  last= z;
 }
 for(int c= 0; c < 2; c++) {
  nomdct(s->channel[c].old, a[c], x[c], 4 * edge[21]);
  memcpy(s->channel[c].old, a[c] + 360, sizeof s->channel[c].old);
  s->channel[c].z= last[6 + c];
 }
}
static f8 logs(f8 x) {
 static const float poly[]= {-.146203534f, .234209851f, -.248821806f, .287075611f, -.360241986f, .480924039f, -.721352759f, 1.44269496f};
 const index8 whole= ((index8)x - 0x3f3504f3) >> 23;
 const f8 m= (f8)((index8)x - (whole << 23)) - 1.f;
 f8 sum= {};
 for(int i= 0; i < 8; i++) sum= sum * m + poly[i];
 return vconv(whole, f8) + sum * m;
}
static void encodelm2(struct nostate *s, float x[2][480], u8 *out, int size, int bands, bool wantdual, const float norm[2][24]) {
 struct prefix p= {.r= {.dst= out, .size= size, .used= 33, .hold= -1, .r= 0x80000000}, .bands= bands, .channels= 2, .lm= 2, .intra= (s->phase & 3) == 0, .trim= 5};
 struct coder *r= &p.r;
 const int budget= 8 * size;
 memset(out, 0, (uz)size);
 bit(r, 0, 15);
 bit(r, 0, 1);
 bit(r, 0, 3);
 bit(r, p.intra, 3);
 float goals[2][24], errors[2][m], levels[2][m], memory[2]= {};
 for(int j= 0; j < 24; j+= 8)
  for(int c= 0; c < 2; c++) store8(goals[c] + j, .5f * logs(load8(norm[c] + j)));
 const float beta= (p.intra ? 4915.f : 12124.f) / 32768.f;
 for(int j= 0; j < bands; j++)
  for(int c= 0; c < 2; c++) {
   const float goal= fmaxf(-18.f, goals[c][j] - (float)normen[j] / 16.f);
   const float predict= p.intra ? 0 : fmaxf(-9.f, s->channel[c].energy[j]) * (21248.f / 32768.f);
   int g= (int)rintf(goal - predict - memory[c]);
   g= coarse(r, max(-21, min(17, g)), budget - tell(r), prob[2][p.intra][j]);
   levels[c][j]= predict + memory[c] + (float)g;
   errors[c][j]= goal - levels[c][j];
   memory[c]+= (float)g - beta * (float)g;
  }
 const int reserve= tell(r) + 5 <= budget;
 for(int j= 0; j < bands; j++) {
  int lp= j ? 5 : 4;
  if(tell(r) + lp <= budget - reserve) bit(r, 0, lp);
 }
 if(tell(r) + 4 <= budget) symbol(r, 0, 7, 32);
 for(int j= 0; j < bands; j++)
  if(tellq(r) + 48 < budget * 8) bit(r, 0, 6);
 if(tellq(r) + 48 <= budget * 8) symbol(r, 41, 87, 128);
 struct longplan pl= splitbits(&p, wantdual);
 const struct plan *b= &pl.band;
 for(int j= 0; j < bands; j++)
  if(b->fine[j] && tell(r) + 2 * b->fine[j] <= budget)
   for(int c= 0; c < 2; c++) {
    int f= b->fine[j], steps= 1 << f, v= max(0, min(steps - 1, (int)floorf((errors[c][j] + .5f) * (float)steps)));
    float z= ((float)v + .5f) / (float)steps - .5f;
    raw(r, (unsigned)v, f);
    errors[c][j]-= z;
    levels[c][j]+= z;
   }
 int bal= b->balance;
 for(int j= 0; j < bands; j++) {
  int t= tellq(r), n= 4 * cwidth(j), base= 4 * edge[j];
  if(j) bal-= t;
  struct spec spec= {r, nullptr, budget * 8 - t - 1, bandlogn[j], j, 0, 0, 2};
  int q= j < b->coded ? max(0, min(16383, min(spec.room + 1, b->shape[j] + bal / min(3, b->coded - j)))) : 0;
  if(j < b->coded) {
   if(pl.dual) {
    writelm2(&spec, x[0] + base, n, q / 2, 2);
    writelm2(&spec, x[1] + base, n, q / 2, 2);
   } else putduo(&spec, x[0] + base, x[1] + base, n, q, 1.f / sqrtf(norm[0][j]), 1.f / sqrtf(norm[1][j]));
  }
  bal+= b->shape[j] + t;
 }
 int left= budget - tell(r);
 for(int i= 0; i < 2; i++)
  for(int j= 0; j < bands && left >= 2; j++)
   if(b->prio[j] == i && b->fine[j] < 8) {
    for(int c= 0; c < 2; c++) {
     int up= errors[c][j] >= 0;
     raw(r, (unsigned)up, 1);
     levels[c][j]+= ((float)up - .5f) / (float)(1 << (b->fine[j] + 1));
    }
    left-= 2;
   }
 finish(r);
 for(int c= 0; c < 2; c++) memcpy(s->channel[c].energy, levels[c], (uz)bands * sizeof(float));
 s->phase++;
}
static int packduo(struct nostate *s, const float *in, u8 *p, int target) {
 float x[2][2][480], norm[2][2][24], power[2]= {}, high[2]= {};
 bool dual[2];
 for(int j= 0; j < 2; j++) {
  float total[2]= {};
  scanlm2(s, in + 960 * j, x[j]);
  for(int c= 0; c < 2; c++)
   for(int band= 0; band < m; band++) {
    const float *at= x[j][c] + 4 * edge[band], e= norm[j][c][band]= 1e-20f + dot(at, at, 4 * cwidth(band));
    total[c]+= e;
    if(band >= 17) high[band >= 19]+= e;
   }
  const float cross= dot(x[j][0], x[j][1], 4 * edge[m]);
  dual[j]= cross * cross < .49f * total[0] * total[1];
  power[j]= total[0] + total[1];
 }
 const float energy= power[0] + power[1];
 const int bands= high[0] + high[1] <= .0001f * energy ? 17 : high[1] <= .0001f * energy ? 19 : m, use= 2 * bands - 12;
 if(use != s->profile) {
  s->phase= 0;
  s->profile= use;
 }
 const int header= (target & 1) ? 1 : 2, each= (target - header) / 2;
 p[0]= (u8)(use << 3 | 4 | (header == 1 ? 1 : 3));
 if(header == 2) p[1]= 2;
 int offset= header, sizes[2]= {each, each};
 const int loud= power[1] > power[0];
 if(target >= 240 && target <= 400 && power[loud] > .88f * energy && power[loud] > 1e3f) {
  p[0]= (u8)(use << 3 | 7);
  p[1]= 128 | 2;
  sizes[loud]+= min(64, 251 - each);
  sizes[1 - loud]= target - 3 - sizes[loud];
  p[2]= (u8)sizes[0];
  offset= 3;
 }
 for(int j= 0; j < 2; j++) {
  encodelm2(s, x[j], p + offset, sizes[j], bands, dual[j], norm[j]);
  offset+= sizes[j];
 }
 return offset;
}
static onceflag init= {};
struct opustx {
 struct nostate enc;
 int bytes;
};
struct opusrx {
 struct nocelt state;
 float gain;
 u8 channels;
};
opustx *opusenc(int bitrate) {
 doonce(&init, noinit);
 opustx *s= calloc(1, sizeof *s);
 opusrate(s, bitrate);
 return s;
}
void opusrate(opustx *s, int bitrate) { s->bytes= (bitrate + 200) / 400; }
void opusreset(opustx *s) { memset(&s->enc, 0, sizeof s->enc); }
void opuswarm(opustx *s, const float *in) {
 for(int i= 0; i < 2 * nosamples; i++) {
  struct nochannel *c= &s->enc.channel[i % 2];
  c->old[i / 2]= in[i] - .85f * c->z;
  c->z= in[i];
 }
}
int encopus(opustx *s, const float *in, u8 *out) { return packduo(&s->enc, in, out, s->bytes); }
opusrx *opusdec(u8 channels, i16 gainq8) {
 doonce(&init, noinit);
 opusrx *s= malloc(sizeof *s);
 wbreset(&s->state);
 s->gain= exp2f((float)gainq8 * 0.00064881408f);
 s->channels= channels;
 return s;
}
void opusback(opusrx *s) { wbreset(&s->state); }
int opuslen(const u8 *data, int len) { return pktparse(data, len, nullptr); }
void decopus(opusrx *s, const u8 *data, int len, float *out) {
 struct nopacket p;
 const int n= pktparse(data, len, &p) * s->channels;
 wbdec48(&s->state, data, &p, out, s->channels);
 for(int i= 0; s->gain != 1 && i < n; i++) out[i]*= s->gain;
}
