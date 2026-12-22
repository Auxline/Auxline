// SPDX-License-Identifier: Apache-2.0
#include "dct.h"
#include "../vec.h"
#include <math.h>
enum { fft_n = 960 / 2, min_half = 60 };
struct iq { float r, i; };
static struct iq phase[2 * fft_n - min_half], twiddle[9], stage_twiddles[fft_n - 15];
static struct iq root(int j) {
 double t = 2 * 3.1415926535897932384626 * j / (double)fft_n;
 return (struct iq){(float)cos(t), (float)sin(t)};
}
void dct_init(void) {
 for(int j = 0; j < 9; j++) twiddle[j] = root(j * 32);
 const int last = fft_n / 2;
 struct iq *roots = stage_twiddles + last - 15;
 for(int j = 0; j < last; ++j) roots[j] = root(j);
 for(int m = 15, step = fft_n / 30; m < last; m *= 2, step >>= 1)
  for(int j = 0; j < m; ++j) stage_twiddles[m - 15 + j] = roots[j * step];
 for(int n = 2 * min_half; n <= 960; n *= 2)
  for(int j = 0; j < n / 2; j++) {
   double t = 3.1415926535897932384626 * (j + .125) / n;
   phase[n / 2 - min_half + j] = (struct iq){(float)cos(t), (float)sin(t)};
  }
}
static void fft5(const f8 *xr, const f8 *xi, f8 *yr, f8 *yi) {
 const f8 x_r = xr[1] + xr[4], x_i = xi[1] + xi[4], y_r = xr[2] + xr[3], y_i = xi[2] + xi[3];
 const f8 u_r = xr[1] - xr[4], u_i = xi[1] - xi[4], v_r = xr[2] - xr[3], v_i = xi[2] - xi[3];
 const f8 fx_r = x_r * .3090169944f, fx_i = x_i * .3090169944f;
 const f8 fy_r = y_r * -.8090169944f, fy_i = y_i * -.8090169944f;
 const f8 gx_r = x_r * -.8090169944f, gx_i = x_i * -.8090169944f;
 const f8 gy_r = y_r * .3090169944f, gy_i = y_i * .3090169944f;
 const f8 hu_r = u_r * .9510565163f, hu_i = u_i * .9510565163f;
 const f8 hv_r = v_r * .5877852523f, hv_i = v_i * .5877852523f;
 const f8 ku_r = u_r * .5877852523f, ku_i = u_i * .5877852523f;
 const f8 kv_r = v_r * .9510565163f, kv_i = v_i * .9510565163f;
 const f8 fs_r = fx_r + fy_r, fs_i = fx_i + fy_i, gs_r = gx_r + gy_r, gs_i = gx_i + gy_i;
 const f8 f_r = xr[0] + fs_r, f_i = xi[0] + fs_i, g_r = xr[0] + gs_r, g_i = xi[0] + gs_i;
 const f8 h_r = hu_r + hv_r, h_i = hu_i + hv_i, k_r = ku_r - kv_r, k_i = ku_i - kv_i;
 const f8 xy_r = x_r + y_r, xy_i = x_i + y_i;
 yr[0] = xr[0] + xy_r;
 yi[0] = xi[0] + xy_i;
 yr[1] = f_r - h_i;
 yi[1] = f_i + h_r;
 yr[4] = f_r + h_i;
 yi[4] = f_i - h_r;
 yr[2] = g_r - k_i;
 yi[2] = g_i + k_r;
 yr[3] = g_r + k_i;
 yi[3] = g_i - k_r;
}
static void putcol(struct iq (*block)[15], int k, f8 r, f8 i) {
 const f8 low = __builtin_shufflevector(r, i, 0, 8, 1, 9, 2, 10, 3, 11), high = __builtin_shufflevector(r, i, 4, 12, 5, 13, 6, 14, 7, 15);
 for(int l = 0; l < 4; l++) {
  block[l][k] = (struct iq){low[2 * l], low[2 * l + 1]};
  block[l + 4][k] = (struct iq){high[2 * l], high[2 * l + 1]};
 }
}
static void fft15(const struct iq *in, struct iq (*block)[15], int stride) {
 for(int o = 0; o < stride; o += 8) {
  f8 xr[15], xi[15], zr[15], zi[15];
  for(int j = 0; j < 3; j++)
   for(int t = 0; t < 5; t++) {
    const f8 x = load8(in + o + (j + 3 * t) * stride), y = load8(in + o + 4 + (j + 3 * t) * stride);
    xr[j * 5 + t] = __builtin_shufflevector(x, y, 0, 2, 4, 6, 8, 10, 12, 14);
    xi[j * 5 + t] = __builtin_shufflevector(x, y, 1, 3, 5, 7, 9, 11, 13, 15);
   }
  for(int j = 0; j < 3; j++) fft5(xr + j * 5, xi + j * 5, zr + j * 5, zi + j * 5);
  for(int k = 0; k < 5; k++) {
   const struct iq wb = twiddle[k], wc = twiddle[2 * k];
   const f8 a_r = zr[k], a_i = zi[k];
   const f8 b_r = zr[k + 5] * wb.r - zi[k + 5] * wb.i, b_i = zr[k + 5] * wb.i + zi[k + 5] * wb.r;
   const f8 c_r = zr[k + 10] * wc.r - zi[k + 10] * wc.i, c_i = zr[k + 10] * wc.i + zi[k + 10] * wc.r;
   const f8 bc_r = b_r + c_r, bc_i = b_i + c_i;
   const f8 half_r = bc_r * .5f, half_i = bc_i * .5f;
   const f8 d_r = a_r - half_r, d_i = a_i - half_i;
   const f8 diff_r = b_r - c_r, diff_i = b_i - c_i;
   const f8 e_r = diff_r * .8660254038f, e_i = diff_i * .8660254038f;
   putcol(block + o, k, a_r + bc_r, a_i + bc_i);
   putcol(block + o, k + 5, d_r - e_i, d_i + e_r);
   putcol(block + o, k + 10, d_r + e_i, d_i - e_r);
  }
 }
}
static f8 rotate_four(f8 real, f8 imag, const struct iq *rotation) {
 const f8 w = load8(rotation);
 const f8 cross = imag * __builtin_shufflevector(w, w, 1, 0, 3, 2, 5, 4, 7, 6);
 return __builtin_shufflevector(real * w - cross, real * w + cross, 0, 9, 2, 11, 4, 13, 6, 15);
}
static f8 rotate_quad(const struct iq *input, const struct iq *rotation) {
 const f8 x = load8(input);
 const f8 real = __builtin_shufflevector(x, x, 0, 0, 2, 2, 4, 4, 6, 6);
 const f8 imag = __builtin_shufflevector(x, x, 1, 1, 3, 3, 5, 5, 7, 7);
 return rotate_four(real, imag, rotation);
}
static void butterfly(struct iq *lo, struct iq *hi, struct iq a, struct iq b, struct iq w) {
 const struct iq c = {b.r * w.r - b.i * w.i, b.r * w.i + b.i * w.r};
 *lo = (struct iq){a.r + c.r, a.i + c.i};
 *hi = (struct iq){a.r - c.r, a.i - c.i};
}
static void fft(struct iq *data, int n) {
 const int stride = n / 15;
 struct iq block[fft_n / 15][15];
 fft15(data, block, stride);
 static const unsigned char reversed[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
 const int shift = __builtin_clz((unsigned)stride) - __builtin_clz((unsigned)(fft_n / 15));
 for(int j = 0; j < stride; j += 2) {
  struct iq *lo = data + j * 15, *hi = lo + 15;
  const struct iq *a = block[reversed[j / 2] >> shift], *b = a + stride / 2 * 15;
  for(int q = 0; q < 4; q++) {
   const int k = q < 3 ? 4 * q : 11;
   const f8 c = rotate_quad(b + k, stage_twiddles + k), x = load8(a + k);
   store8(lo + k, x + c);
   store8(hi + k, x - c);
  }
 }
 for(int m = 30; m < n; m *= 2) {
  const struct iq *const w = stage_twiddles + (m - 15);
  for(int base = 0; base < n; base += 2 * m) {
   struct iq *lo = data + base, *hi = lo + m;
   int k = 0;
   for(; k + 4 <= m; k += 4) {
    const f8 b = rotate_quad(hi + k, w + k);
    const f8 a = load8(lo + k);
    store8(lo + k, a + b);
    store8(hi + k, a - b);
   }
   for(; k < m; k++) butterfly(lo + k, hi + k, lo[k], hi[k], w[k]);
  }
 }
}
void dct_run(const float *in, float *out, int n) {
 const int half = n / 2;
 const struct iq *rot = phase + (half - min_half);
 struct iq data[fft_n];
 for(int j = 0; j < half; j += 4) {
  const f8 front = load8(in + 2 * j), back = load8(in + n - 8 - 2 * j);
  const f8 real = __builtin_shufflevector(front, front, 0, 0, 2, 2, 4, 4, 6, 6);
  const f8 imag = -__builtin_shufflevector(back, back, 7, 7, 5, 5, 3, 3, 1, 1);
  store8(data + j, rotate_four(real, imag, rot + j));
 }
 fft(data, half);
 for(int first = 0, last = half - 4; first <= last; first += 4, last -= 4) {
  const f8 front = rotate_quad(data + first, rot + first);
  const f8 back = rotate_quad(data + last, rot + last);
  store8(out + 2 * first, __builtin_shufflevector(front, back, 0, 15, 2, 13, 4, 11, 6, 9));
  store8(out + 2 * last, __builtin_shufflevector(back, front, 0, 15, 2, 13, 4, 11, 6, 9));
 }
}
