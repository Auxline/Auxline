// SPDX-License-Identifier: Apache-2.0
#include "celt.h"
#include "../vec.h"
#include <math.h>
enum { fftn= 960 / 2, minhalf= 60 };
struct iq { float r, i; };
static struct iq phase[2 * fftn - minhalf], twiddle[9], twiddles[fftn - 15];
static struct iq root(int j) {
 double t= 2 * 3.1415926535897932384626 * j / (double)fftn;
 return (struct iq){(float)cos(t), (float)sin(t)};
}
static void dctinit(void) {
 for(int j= 0; j < 9; j++) twiddle[j]= root(j * 32);
 const int last= fftn / 2;
 struct iq *roots= twiddles + last - 15;
 for(int j= 0; j < last; ++j) roots[j]= root(j);
 for(int m= 15, step= fftn / 30; m < last; m*= 2, step>>= 1)
  for(int j= 0; j < m; ++j) twiddles[m - 15 + j]= roots[j * step];
 for(int n= 2 * minhalf; n <= 960; n*= 2)
  for(int j= 0; j < n / 2; j++) {
   double t= 3.1415926535897932384626 * (j + .125) / n;
   phase[n / 2 - minhalf + j]= (struct iq){(float)cos(t), (float)sin(t)};
  }
}
static void fft5(const f8 *xr, const f8 *xi, f8 *yr, f8 *yi) {
 const f8 xre= xr[1] + xr[4], xim= xi[1] + xi[4], yre= xr[2] + xr[3], yim= xi[2] + xi[3];
 const f8 ure= xr[1] - xr[4], uim= xi[1] - xi[4], vre= xr[2] - xr[3], vim= xi[2] - xi[3];
 const f8 fxre= xre * .3090169944f, fxim= xim * .3090169944f;
 const f8 fyre= yre * -.8090169944f, fyim= yim * -.8090169944f;
 const f8 gxre= xre * -.8090169944f, gxim= xim * -.8090169944f;
 const f8 gyre= yre * .3090169944f, gyim= yim * .3090169944f;
 const f8 hure= ure * .9510565163f, huim= uim * .9510565163f;
 const f8 hvre= vre * .5877852523f, hvim= vim * .5877852523f;
 const f8 kure= ure * .5877852523f, kuim= uim * .5877852523f;
 const f8 kvre= vre * .9510565163f, kvim= vim * .9510565163f;
 const f8 fsre= fxre + fyre, fsim= fxim + fyim, gsre= gxre + gyre, gsim= gxim + gyim;
 const f8 fre= xr[0] + fsre, fim= xi[0] + fsim, gre= xr[0] + gsre, gim= xi[0] + gsim;
 const f8 hre= hure + hvre, him= huim + hvim, kre= kure - kvre, kim= kuim - kvim;
 const f8 xyre= xre + yre, xyim= xim + yim;
 yr[0]= xr[0] + xyre;
 yi[0]= xi[0] + xyim;
 yr[1]= fre - him;
 yi[1]= fim + hre;
 yr[4]= fre + him;
 yi[4]= fim - hre;
 yr[2]= gre - kim;
 yi[2]= gim + kre;
 yr[3]= gre + kim;
 yi[3]= gim - kre;
}
static void putcol(struct iq (*block)[15], int k, f8 r, f8 i) {
 const f8 low= __builtin_shufflevector(r, i, 0, 8, 1, 9, 2, 10, 3, 11), high= __builtin_shufflevector(r, i, 4, 12, 5, 13, 6, 14, 7, 15);
 for(int l= 0; l < 4; l++) {
  block[l][k]= (struct iq){low[2 * l], low[2 * l + 1]};
  block[l + 4][k]= (struct iq){high[2 * l], high[2 * l + 1]};
 }
}
static void fft15(const struct iq *in, struct iq (*block)[15], int stride) {
 for(int o= 0; o < stride; o+= 8) {
  f8 xr[15], xi[15], zr[15], zi[15];
  for(int j= 0; j < 3; j++)
   for(int t= 0; t < 5; t++) {
    const f8 x= load8(in + o + (j + 3 * t) * stride), y= load8(in + o + 4 + (j + 3 * t) * stride);
    xr[j * 5 + t]= __builtin_shufflevector(x, y, 0, 2, 4, 6, 8, 10, 12, 14);
    xi[j * 5 + t]= __builtin_shufflevector(x, y, 1, 3, 5, 7, 9, 11, 13, 15);
   }
  for(int j= 0; j < 3; j++) fft5(xr + j * 5, xi + j * 5, zr + j * 5, zi + j * 5);
  for(int k= 0; k < 5; k++) {
   const struct iq wb= twiddle[k], wc= twiddle[2 * k];
   const f8 are= zr[k], aim= zi[k];
   const f8 bre= zr[k + 5] * wb.r - zi[k + 5] * wb.i, bim= zr[k + 5] * wb.i + zi[k + 5] * wb.r;
   const f8 cre= zr[k + 10] * wc.r - zi[k + 10] * wc.i, cim= zr[k + 10] * wc.i + zi[k + 10] * wc.r;
   const f8 bcre= bre + cre, bcim= bim + cim;
   const f8 halfr= bcre * .5f, halfi= bcim * .5f;
   const f8 dre= are - halfr, dim= aim - halfi;
   const f8 diffr= bre - cre, diffi= bim - cim;
   const f8 ere= diffr * .8660254038f, eim= diffi * .8660254038f;
   putcol(block + o, k, are + bcre, aim + bcim);
   putcol(block + o, k + 5, dre - eim, dim + ere);
   putcol(block + o, k + 10, dre + eim, dim - ere);
  }
 }
}
static f8 rotfour(f8 real, f8 imag, const struct iq *rotation) {
 const f8 w= load8(rotation);
 const f8 cross= imag * __builtin_shufflevector(w, w, 1, 0, 3, 2, 5, 4, 7, 6);
 return __builtin_shufflevector(real * w - cross, real * w + cross, 0, 9, 2, 11, 4, 13, 6, 15);
}
static f8 rotquad(const struct iq *input, const struct iq *rotation) {
 const f8 x= load8(input);
 const f8 real= __builtin_shufflevector(x, x, 0, 0, 2, 2, 4, 4, 6, 6);
 const f8 imag= __builtin_shufflevector(x, x, 1, 1, 3, 3, 5, 5, 7, 7);
 return rotfour(real, imag, rotation);
}
static void butterfly(struct iq *lo, struct iq *hi, struct iq a, struct iq b, struct iq w) {
 const struct iq c= {b.r * w.r - b.i * w.i, b.r * w.i + b.i * w.r};
 *lo= (struct iq){a.r + c.r, a.i + c.i};
 *hi= (struct iq){a.r - c.r, a.i - c.i};
}
static void fft(struct iq *data, int n) {
 const int stride= n / 15;
 struct iq block[fftn / 15][15];
 fft15(data, block, stride);
 static const unsigned char reversed[16]= {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
 const int shift= __builtin_clz((unsigned)stride) - __builtin_clz((unsigned)(fftn / 15));
 for(int j= 0; j < stride; j+= 2) {
  struct iq *lo= data + j * 15, *hi= lo + 15;
  const struct iq *a= block[reversed[j / 2] >> shift], *b= a + stride / 2 * 15;
  for(int q= 0; q < 4; q++) {
   const int k= q < 3 ? 4 * q : 11;
   const f8 c= rotquad(b + k, twiddles + k), x= load8(a + k);
   store8(lo + k, x + c);
   store8(hi + k, x - c);
  }
 }
 for(int m= 30; m < n; m*= 2) {
  const struct iq *const w= twiddles + (m - 15);
  for(int base= 0; base < n; base+= 2 * m) {
   struct iq *lo= data + base, *hi= lo + m;
   int k= 0;
   for(; k + 4 <= m; k+= 4) {
    const f8 b= rotquad(hi + k, w + k);
    const f8 a= load8(lo + k);
    store8(lo + k, a + b);
    store8(hi + k, a - b);
   }
   for(; k < m; k++) butterfly(lo + k, hi + k, lo[k], hi[k], w[k]);
  }
 }
}
void dctrun(const float *in, float *out, int n) {
 const int half= n / 2;
 const struct iq *rot= phase + (half - minhalf);
 struct iq data[fftn];
 for(int j= 0; j < half; j+= 4) {
  const f8 front= load8(in + 2 * j), back= load8(in + n - 8 - 2 * j);
  const f8 real= __builtin_shufflevector(front, front, 0, 0, 2, 2, 4, 4, 6, 6);
  const f8 imag= -__builtin_shufflevector(back, back, 7, 7, 5, 5, 3, 3, 1, 1);
  store8(data + j, rotfour(real, imag, rot + j));
 }
 fft(data, half);
 for(int first= 0, last= half - 4; first <= last; first+= 4, last-= 4) {
  const f8 front= rotquad(data + first, rot + first);
  const f8 back= rotquad(data + last, rot + last);
  store8(out + 2 * first, __builtin_shufflevector(front, back, 0, 15, 2, 13, 4, 11, 6, 9));
  store8(out + 2 * last, __builtin_shufflevector(back, front, 0, 15, 2, 13, 4, 11, 6, 9));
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
