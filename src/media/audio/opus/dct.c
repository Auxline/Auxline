// SPDX-License-Identifier: Apache-2.0
#include "dct.h"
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
static void fft5(const float *xr, const float *xi, float *yr, float *yi) {
 const float x_r = xr[1] + xr[4], x_i = xi[1] + xi[4], y_r = xr[2] + xr[3], y_i = xi[2] + xi[3];
 const float u_r = xr[1] - xr[4], u_i = xi[1] - xi[4], v_r = xr[2] - xr[3], v_i = xi[2] - xi[3];
 const float fx_r = x_r * .3090169944f, fx_i = x_i * .3090169944f;
 const float fy_r = y_r * -.8090169944f, fy_i = y_i * -.8090169944f;
 const float gx_r = x_r * -.8090169944f, gx_i = x_i * -.8090169944f;
 const float gy_r = y_r * .3090169944f, gy_i = y_i * .3090169944f;
 const float hu_r = u_r * .9510565163f, hu_i = u_i * .9510565163f;
 const float hv_r = v_r * .5877852523f, hv_i = v_i * .5877852523f;
 const float ku_r = u_r * .5877852523f, ku_i = u_i * .5877852523f;
 const float kv_r = v_r * .9510565163f, kv_i = v_i * .9510565163f;
 const float fs_r = fx_r + fy_r, fs_i = fx_i + fy_i, gs_r = gx_r + gy_r, gs_i = gx_i + gy_i;
 const float f_r = xr[0] + fs_r, f_i = xi[0] + fs_i, g_r = xr[0] + gs_r, g_i = xi[0] + gs_i;
 const float h_r = hu_r + hv_r, h_i = hu_i + hv_i, k_r = ku_r - kv_r, k_i = ku_i - kv_i;
 const float xy_r = x_r + y_r, xy_i = x_i + y_i;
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
static void fft15_blocks(const struct iq *in, float (*block_r)[fft_n / 15], float (*block_i)[fft_n / 15], int stride) {
 for(int o = 0; o < stride; o++) {
  float xr[15], xi[15], zr[15], zi[15];
  for(int j = 0; j < 3; j++)
   for(int t = 0; t < 5; t++) {
    xr[j * 5 + t] = in[o + (j + 3 * t) * stride].r;
    xi[j * 5 + t] = in[o + (j + 3 * t) * stride].i;
   }
  for(int j = 0; j < 3; j++) fft5(xr + j * 5, xi + j * 5, zr + j * 5, zi + j * 5);
  for(int k = 0; k < 5; k++) {
   const struct iq wb = twiddle[k], wc = twiddle[2 * k];
   const float a_r = zr[k], a_i = zi[k];
   const float b_r = zr[k + 5] * wb.r - zi[k + 5] * wb.i, b_i = zr[k + 5] * wb.i + zi[k + 5] * wb.r;
   const float c_r = zr[k + 10] * wc.r - zi[k + 10] * wc.i, c_i = zr[k + 10] * wc.i + zi[k + 10] * wc.r;
   const float bc_r = b_r + c_r, bc_i = b_i + c_i;
   const float half_r = bc_r * .5f, half_i = bc_i * .5f;
   const float d_r = a_r - half_r, d_i = a_i - half_i;
   const float diff_r = b_r - c_r, diff_i = b_i - c_i;
   const float e_r = diff_r * .8660254038f, e_i = diff_i * .8660254038f;
   block_r[k][o] = a_r + bc_r;
   block_i[k][o] = a_i + bc_i;
   block_r[k + 5][o] = d_r - e_i;
   block_i[k + 5][o] = d_i + e_r;
   block_r[k + 10][o] = d_r + e_i;
   block_i[k + 10][o] = d_i - e_r;
  }
 }
}
typedef float iq_lanes [[gnu::vector_size(32)]];
static iq_lanes lane_load(const void *p) {
 iq_lanes v;
 __builtin_memcpy_inline(&v, p, sizeof v);
 return v;
}
static void lane_store(void *p, iq_lanes v) { __builtin_memcpy_inline(p, &v, sizeof v); }
static iq_lanes rotate_four(iq_lanes real, iq_lanes imag, const struct iq *rotation) {
 const iq_lanes w = lane_load(rotation);
 const iq_lanes cross = __builtin_shufflevector(-w, w, 1, 8, 3, 10, 5, 12, 7, 14);
 return real * w + imag * cross;
}
static iq_lanes rotate_quad(const struct iq *input, const struct iq *rotation) {
 const iq_lanes x = lane_load(input);
 const iq_lanes real = __builtin_shufflevector(x, x, 0, 0, 2, 2, 4, 4, 6, 6);
 const iq_lanes imag = __builtin_shufflevector(x, x, 1, 1, 3, 3, 5, 5, 7, 7);
 return rotate_four(real, imag, rotation);
}
static void butterfly(struct iq *lo, struct iq *hi, struct iq a, struct iq b, struct iq w) {
 const struct iq c = {b.r * w.r - b.i * w.i, b.r * w.i + b.i * w.r};
 *lo = (struct iq){a.r + c.r, a.i + c.i};
 *hi = (struct iq){a.r - c.r, a.i - c.i};
}
static void fft(struct iq *data, int n) {
 const int stride = n / 15;
 float block_r[15][fft_n / 15], block_i[15][fft_n / 15];
 fft15_blocks(data, block_r, block_i, stride);
 static const unsigned char reversed[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
 const int shift = __builtin_clz((unsigned)stride) - __builtin_clz((unsigned)(fft_n / 15));
 for(int j = 0; j < stride; j += 2) {
  struct iq *lo = data + j * 15, *hi = lo + 15;
  const int offset = reversed[j / 2] >> shift, upper = offset + stride / 2;
  for(int k = 0; k < 15; k++) butterfly(lo + k, hi + k, (struct iq){block_r[k][offset], block_i[k][offset]}, (struct iq){block_r[k][upper], block_i[k][upper]}, stage_twiddles[k]);
 }
 for(int m = 30; m < n; m *= 2) {
  const struct iq *const w = stage_twiddles + (m - 15);
  for(int base = 0; base < n; base += 2 * m) {
   struct iq *lo = data + base, *hi = lo + m;
   int k = 0;
   for(; k + 4 <= m; k += 4) {
    const iq_lanes b = rotate_quad(hi + k, w + k);
    const iq_lanes a = lane_load(lo + k);
    lane_store(lo + k, a + b);
    lane_store(hi + k, a - b);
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
  const iq_lanes front = lane_load(in + 2 * j), back = lane_load(in + n - 8 - 2 * j);
  const iq_lanes real = __builtin_shufflevector(front, front, 0, 0, 2, 2, 4, 4, 6, 6);
  const iq_lanes imag = -__builtin_shufflevector(back, back, 7, 7, 5, 5, 3, 3, 1, 1);
  lane_store(data + j, rotate_four(real, imag, rot + j));
 }
 fft(data, half);
 for(int first = 0, last = half - 4; first <= last; first += 4, last -= 4) {
  const iq_lanes front = rotate_quad(data + first, rot + first);
  const iq_lanes back = rotate_quad(data + last, rot + last);
  lane_store(out + 2 * first, __builtin_shufflevector(front, back, 0, 15, 2, 13, 4, 11, 6, 9));
  lane_store(out + 2 * last, __builtin_shufflevector(back, front, 0, 15, 2, 13, 4, 11, 6, 9));
 }
}
