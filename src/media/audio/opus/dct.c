// SPDX-License-Identifier: Apache-2.0
#include "celt.h"
#include "../vec.h"
#include <math.h>
enum { minhalf= 60 };
typedef float wave[2][960];
typedef struct pair { f8 r, i; } pair;
static wave phase, turns;
static float third[2][5][2];
static void dctinit(void) {
 for(int m= 15, at= 0; m <= 240; at+= (m + 7) & ~7, m*= 4)
  for(int k= 0; k < 3 * m; k++) {
   const double t= 2 * M_PI * (k / m + 1) * (k % m) / (4 * m);
   turns[0][k / m * 320 + at + k % m]= (float)cos(t);
   turns[1][k / m * 320 + at + k % m]= (float)sin(t);
  }
 for(int k= 0; k < 10; k++) {
  const double t= 2 * M_PI * (k / 5 + 1) * (k % 5) / 15;
  third[k / 5][k % 5][0]= (float)cos(t);
  third[k / 5][k % 5][1]= (float)sin(t);
 }
 for(int half= minhalf; half <= 480; half*= 2)
  for(int j= 0; j < half; j++) {
   const double t= M_PI * (j + .125) / (2 * half);
   phase[0][half - minhalf + j]= (float)cos(t);
   phase[1][half - minhalf + j]= (float)sin(t);
  }
}
static pair get(const wave w, long at) { return (pair){load8(w[0] + at), load8(w[1] + at)}; }
static void put(wave w, long at, pair v) {
 store8(w[0] + at, v.r);
 store8(w[1] + at, v.i);
}
static pair add(pair a, pair b) { return (pair){a.r + b.r, a.i + b.i}; }
static pair sub(pair a, pair b) { return (pair){a.r - b.r, a.i - b.i}; }
static pair lean(pair a, pair b, float x) { return (pair){a.r + b.r * x, a.i + b.i * x}; }
static pair turn(pair a, pair b, float x) { return (pair){a.r - b.i * x, a.i + b.r * x}; }
static pair spin(pair a, pair b) { return (pair){a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r}; }
static void turn8(f8 *v) {
 turn4(v);
 turn4(v + 4);
 for(int k= 0; k < 4; k++) {
  const f8 low= v[k], high= v[k + 4];
  v[k]= __builtin_shufflevector(low, high, 0, 1, 2, 3, 8, 9, 10, 11);
  v[k + 4]= __builtin_shufflevector(low, high, 4, 5, 6, 7, 12, 13, 14, 15);
 }
}
static void fft5(const pair *x, pair *y) {
 const pair a= add(x[1], x[4]), b= add(x[2], x[3]), c= sub(x[1], x[4]), d= sub(x[2], x[3]);
 const pair e= lean(lean(x[0], a, .3090169944f), b, -.8090169944f), f= lean(lean(x[0], a, -.8090169944f), b, .3090169944f);
 const pair g= lean(c, d, .6180339887f), h= lean(d, c, -.6180339887f);
 y[0]= add(add(x[0], a), b);
 y[1]= turn(e, g, .9510565163f);
 y[2]= turn(f, h, -.9510565163f);
 y[3]= turn(f, h, .9510565163f);
 y[4]= turn(e, g, -.9510565163f);
}
static void fft15(const wave in, wave out, int at, int stride) {
 pair x[5], y[3][5], z[16];
 for(int j= 0; j < 3; j++) {
  for(int k= 0; k < 5; k++) x[k]= get(in, at + (j + 3 * k) * stride);
  fft5(x, y[j]);
 }
 for(int k= 0; k < 5; k++) {
  const float *const p= third[0][k], *const q= third[1][k];
  const pair b= spin(y[1][k], (pair){p[0] - (f8){}, p[1] - (f8){}}), c= spin(y[2][k], (pair){q[0] - (f8){}, q[1] - (f8){}});
  const pair s= add(b, c), d= sub(b, c), e= lean(y[0][k], s, -.5f);
  z[k]= add(y[0][k], s);
  z[k + 5]= turn(e, d, .8660254038f);
  z[k + 10]= turn(e, d, -.8660254038f);
 }
 z[15]= z[14];
 for(int k= 0; k < 16; k+= 8) {
  f8 r[8], i[8];
  for(int l= 0; l < 8; l++) {
   r[l]= z[k + l].r;
   i[l]= z[k + l].i;
  }
  turn8(r);
  turn8(i);
  for(int l= 0; l < 8; l++) put(out, (at + l) * 16 + k, (pair){r[l], i[l]});
 }
}
static void radix4(const wave in, int from, int gap, wave out, int to, int m, int at) {
 for(int k= (m - 1) & ~7; k >= 0; k-= 8) {
  pair x[4]= {get(in, from + k)};
  for(int j= 1; j < 4; j++) x[j]= spin(get(in, from + j * gap + k), get(turns, (j - 1) * 320 + at + k));
  const pair a= add(x[0], x[2]), b= sub(x[0], x[2]), c= add(x[1], x[3]), d= sub(x[1], x[3]);
  put(out, to + k, add(a, c));
  put(out, to + m + k, turn(b, d, 1));
  put(out, to + 2 * m + k, sub(a, c));
  put(out, to + 3 * m + k, turn(b, d, -1));
 }
}
static void radix2(const wave in, wave out, int m, int at) {
 for(int k= (m - 1) & ~7; k >= 0; k-= 8) {
  const pair a= get(in, k), b= spin(get(in, m + k), get(turns, 320 + at + k));
  put(out, k, add(a, b));
  put(out, m + k, sub(a, b));
 }
}
static bool fft(wave a, wave b, int n) {
 const int stride= n / 15;
 for(int j= 0; j < stride; j+= 8) fft15(a, b, j, stride);
 for(int j= 0; j < stride / 4; j++) radix4(b, 16 * (stride > 16 ? j % 4 * 2 + j / 4 : j), 4 * stride, a, 60 * j, 15, 0);
 for(int j= 0; j < n / 240; j++) radix4(a, 240 * j, 60, b, 240 * j, 60, 16);
 if(n == 120) radix2(a, b, 60, 16);
 if(n == 480) radix2(b, a, 240, 80);
 return n == 120 || n == 240;
}
void dctrun(const float *in, float *out, int n) {
 const long half= n / 2, skew= half - minhalf;
 wave z[2];
 for(long j= 0; j < half; j+= 8) {
  if(j > half - 8) j= half - 8;
  const float *front= in + 2 * j, *back= in + n - 16 - 2 * j;
  const f8 r= __builtin_shufflevector(load8(front), load8(front + 8), 0, 2, 4, 6, 8, 10, 12, 14);
  const f8 i= -__builtin_shufflevector(load8(back), load8(back + 8), 15, 13, 11, 9, 7, 5, 3, 1);
  put(z[0], j, spin((pair){r, i}, get(phase, skew + j)));
 }
 const float (*const x)[960]= z[fft(z[0], z[1], (int)half)];
 for(long j= 0, l; j < half; j+= 8) {
  if(j > half - 8) j= half - 8;
  l= half - 8 - j;
  const f8 r= spin(get(x, j), get(phase, skew + j)).r, i= spin(get(x, l), get(phase, skew + l)).i;
  store8(out + 2 * j, __builtin_shufflevector(r, i, 0, 15, 1, 14, 2, 13, 3, 12));
  store8(out + 2 * j + 8, __builtin_shufflevector(r, i, 4, 11, 5, 10, 6, 9, 7, 8));
 }
}
static float win[nooverlap];
void mdctinit(float *weights) {
 dctinit();
 for(int j= 0; j < nooverlap; j++) {
  double f= sin(3.14159265358979323846 * (j + .5) / (2 * nooverlap));
  win[j]= (float)sin(1.57079632679489661923 * f * f);
  weights[j]= win[j] * win[j];
 }
}
void nomdct(const float *old, const float *in, float *coeff, int active) {
 enum { n= 480, laphalf= nooverlap / 2 };
 float x[n];
 const int half= n / 2, last= n - 1 - laphalf;
 for(int j= 0; j < laphalf; j++) {
  const float a= in[last + 1 + j] * win[laphalf - 1 - j];
  const float b= in[last - j] * win[laphalf + j];
  x[j]= -a - b;
 }
 for(int j= laphalf; j < half; j++) x[j]= -0.f - in[last - j];
 for(int j= half; j < n - laphalf; j++) x[j]= 0.f - in[last - j];
 for(int j= 0; j < laphalf; j++) {
  const int mirror= nooverlap - 1 - j;
  x[n - laphalf + j]= old[j] * win[j] - old[mirror] * win[mirror];
 }
 dctrun(x, coeff, n);
 const float scale= 65536.f / (float)n;
 for(int j= 0; j < active; j++) coeff[j]*= scale;
}
void unmdct(const float *x, float *pcm, float *tail, int n) {
 enum { half= nooverlap / 2 };
 for(int j= 0; j < half; j++) pcm[j]= x[n - half + j] * win[j] + tail[j];
 for(int j= half; j < nooverlap; j++) pcm[j]= (-x[n + half - 1 - j]) * win[j] + tail[j];
 for(int j= nooverlap; j < n; j++) pcm[j]= -x[n + half - 1 - j];
 for(int j= 0; j < half; j++) tail[j]= (-x[half - 1 - j]) * win[nooverlap - 1 - j];
 for(int j= half; j < nooverlap; j++) tail[j]= (-x[j - half]) * win[nooverlap - 1 - j];
}
