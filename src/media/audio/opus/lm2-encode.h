// SPDX-License-Identifier: Apache-2.0
static int coarse(struct coder *r, int gain, int room, const uint8_t p[2]) {
 if(room < 15) {
  if(room < 1) return -1;
  if(room == 1) {
   int x = gain < 0;
   bit(r, x, 1);
   return -x;
  }
  gain = max(-1, min(1, gain));
  unsigned i = gain < 0 ? 2 : gain > 0 ? 3 : 0;
  symbol(r, i, i + (gain ? 1 : 2), 4);
  return gain;
 }
 const unsigned z = p[0] * 128u, d = p[1] * 64u;
 if(!gain) {
  symbol(r, 0, z, 32768);
  return 0;
 }
 unsigned a = z, f = ((32736 - z) * (16384 - d) >> 15) + 1;
 int limit = abs(gain);
 unsigned pos = gain > 0;
 for(int k = 1;; k++) {
  if(k == limit || a + 2 * f >= 32768) {
   if(a + pos * f >= 32768) pos = 0;
   a += pos * f;
   symbol(r, a, a + f < 32768 ? a + f : 32768, 32768);
   return pos ? k : -k;
  }
  a += 2 * f;
  f = ((2 * (f - 1) * d) >> 15) + 1;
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
static f8 pick(index8 yes, f8 a, f8 b) { return (f8)choose(yes, (index8)a, (index8)b); }
static f8 share(f8 size, index8 y, float half) { return size / (__builtin_convertvector(y, f8) + half); }
static int argmax(const f8 *score, int rows) {
 index8 best = (index8)score[0], at = lanes;
 for(int i = 1; i < rows; i++) {
  const index8 v = (index8)score[i], up = v > best;
  best = choose(up, v, best);
  at = choose(up, lanes + 8 * i, at);
 }
 return __builtin_reduce_min(at | ((best != __builtin_reduce_max(best)) & 127));
}
[[gnu::always_inline]] static inline void encode_vector(struct coder *r, const float *x, int n, int k, uint32_t total, float l1, int rows) {
 union scores size, score, next;
 union counts y;
 const float scale = l1 > 1e-15f ? ((float)k - .375f) / l1 : 0;
 int sum = 0;
 for(int i = 0; i < rows; i++) {
  size.row[i] = (f8)((index8)load8(x + 8 * i) & INT32_MAX & (lanes + 8 * i < n));
  y.row[i] = __builtin_convertvector(size.row[i] * scale, index8);
  sum += __builtin_reduce_add(y.row[i]);
 }
 if(sum < k && l1 == 0.f) {
  y.at[0] = k;
  sum = k;
 }
 if(sum < k) {
  int batch = 0;
  const float cutoff = scale > 0.f && sum + 1 < k ? 1.f / scale : INFINITY;
  for(int i = 0; i < rows; i++) {
   next.row[i] = share(size.row[i], y.row[i], 1.5f);
   score.row[i] = share(size.row[i], y.row[i], .5f);
   batch -= __builtin_reduce_add(score.row[i] >= cutoff);
  }
  if(batch && batch <= k - sum) {
   sum += batch;
   for(int i = 0; i < rows; i++) {
    const index8 up = score.row[i] >= cutoff;
    y.row[i] -= up;
    score.row[i] = pick(up, next.row[i], score.row[i]);
    next.row[i] = share(size.row[i], y.row[i], 1.5f);
   }
  }
  for(; sum < k; sum++) {
   const int best = argmax(score.row, rows);
   y.at[best]++;
   score.at[best] = next.at[best];
   next.at[best] = size.at[best] / ((float)y.at[best] + 1.5f);
  }
 }
 union counts minus;
 for(int i = 0; i < rows; i++) minus.row[i] = (load8(x + 8 * i) < 0.f) & (y.row[i] > 0);
 int last = y.at[n - 1];
 uint32_t idx = minus.at[n - 1] & 1;
 for(int j = n - 2; j >= 0; j--) {
  const uint32_t *row = urow(n - j);
  idx += row[last];
  last += y.at[j];
  idx += row[(last + 1) & minus.at[j]];
 }
 if(idx >= total) {
  r->bad = 1;
  return;
 }
 integer(r, idx, total);
}
static float stereo_angle(float a, float b) {
 const float hi = fmaxf(a, b), lo = fminf(a, b);
 if(hi <= 1e-20f) return 0;
 const float z = sqrtf(lo / hi), zz = z * z;
 const float ang = (.6366197724f * z) * (1.f + zz * (-.3328895f + zz * (.1938925f + zz * (-.1173503f + zz * .0411121f))));
 return b > a ? 1.f - ang : ang;
}
static void write_part_lm2(struct spec *, const float *, int, int, int);
static inline void write_split(struct spec *s, const float *x, const float *y, int n, int b, int lm, int a) {
 const int mid = max(0, min(b, (b - angle_delta(n, a)) / 2)), side = b - mid, prev = s->room;
 const bool mid_first = mid >= side;
 const int first = mid_first ? mid : side, second = mid_first ? side : mid;
 write_part_lm2(s, mid_first ? x : y, n, first, lm);
 const int rebate = first - (prev - s->room) - 24;
 write_part_lm2(s, mid_first ? y : x, n, second + (a != (mid_first ? 0 : 16384) && rebate > 0 ? rebate : 0), lm);
}
static void write_part_lm2(struct spec *s, const float *x, int n, int b, int lm) {
 const uint8_t *cache = cache_bits50 + cache_index50[(lm + 1) * m + s->band];
 if(lm != -1 && n > 2 && b > cache[cache[0]] + 12) {
  const int half = n / 2;
  int top = s->logn + (lm - 1) * 8;
  int lev = angle_levels(b, top, 2 * half - 1, top / 2 - 4), t = tellq(s->r), theta = 0;
  if(lev > 1) {
   float l = 0, r = 0;
   for(int i = 0; i < half; i++) {
    l += x[i] * x[i];
    r += x[i + half] * x[i + half];
   }
   theta = max(0, min(lev, (int)lrintf((float)lev * stereo_angle(l, r))));
   int h = lev / 2 + 1, tot = h * h, y = min(theta, lev - theta), lo = y * (y + 1) / 2;
   if(theta >= h) lo = tot - lo - y - 1;
   symbol(s->r, (uint32_t)lo, (uint32_t)(lo + y + 1), (uint32_t)tot);
  }
  int used = tellq(s->r) - t;
  b -= used;
  s->room -= used;
  write_split(s, x, x + half, half, b, lm - 1, theta * 16384 / lev);
  return;
 }
 float l1 = 0;
 for(int j = 0; j < n; j++) l1 += fabsf(x[j]);
 int q = pulse_index(cache, b, s->room);
 if(q) {
  int k = pulses(q);
  uint32_t v = urow(n)[k] + urow(n)[k + 1];
  if(!v) {
   s->r->bad = 1;
   return;
  }
  if(n <= 8) encode_vector(s->r, x, n, k, v, l1, 1);
  else encode_vector(s->r, x, n, k, v, l1, (n + 7) / 8);
  s->room -= cache[q] + 1;
 }
}
static void write_stereo(struct spec *s, float *x, float *y, int n, int b, float l, float r) {
 const int top = s->logn + s->lm * 8;
 const int lev = angle_levels(b, top, 2 * n - 1, top / 2 - 4), t = tellq(s->r);
 int theta = 0;
 if(lev == 1) {
  if(b > 16 && s->room > 16) {
   float xy = 0;
   for(int i = 0; i < n; i++) xy += x[i] * y[i];
   bit(s->r, xy < 0, 2);
   if(xy < 0) r = -r;
  }
  for(int i = 0; i < n; i++) x[i] = l * x[i] + r * y[i];
 } else {
  float mid = 0, side = 0;
  for(int i = 0; i < n; i++) {
   const float a = l * x[i], z = r * y[i];
   x[i] = a + z;
   y[i] = z - a;
   mid += x[i] * x[i];
   side += y[i] * y[i];
  }
  theta = max(0, min(lev, (int)lrintf((float)lev * stereo_angle(mid, side))));
  const int h = lev / 2, low = theta <= h ? 3 * theta : 3 * (h + 1) + theta - h - 1;
  symbol(s->r, (uint32_t)low, (uint32_t)(low + (theta <= h ? 3 : 1)), (uint32_t)(4 * h + 3));
 }
 int used = tellq(s->r) - t;
 b -= used;
 s->room -= used;
 write_split(s, x, y, n, b, s->lm, theta * 16384 / lev);
}
static void analyze_lm2(struct no_state *s, const float *in, float x[2][480]) {
 for(int c = 0; c < 2; c++) {
  float a[600];
  memcpy(a, s->channel[c].old, sizeof s->channel[c].old);
  a[120] = in[c] - .85f * s->channel[c].z;
  for(int i = 1; i < 480; i++) a[120 + i] = in[2 * i + c] - .85f * in[2 * (i - 1) + c];
  no_mdct(a, x[c], 4 * edge[21]);
  memcpy(s->channel[c].old, a + 480, sizeof s->channel[c].old);
  s->channel[c].z = in[2 * 479 + c];
 }
}
static int encode_lm2(struct no_state *s, float x[2][480], uint8_t *out, int size, int bands, bool prefer_dual, const float norm[2][m]) {
 struct prefix p = {.r = {.dst = out, .size = size, .used = 33, .hold = -1, .r = 0x80000000}, .bands = bands, .channels = 2, .lm = 2, .intra = (s->phase & 3) == 0, .trim = 5};
 struct coder *r = &p.r;
 const int budget = 8 * size;
 memset(out, 0, (size_t)size);
 bit(r, 0, 15);
 if(tell(r) + 16 <= budget) bit(r, 0, 1);
 if(tell(r) + 3 <= budget) bit(r, 0, 3);
 if(tell(r) + 3 <= budget) bit(r, p.intra, 3);
 else p.intra = 0;
 float errors[2][m], levels[2][m], memory[2] = {};
 const float beta = (p.intra ? 4915.f : 12124.f) / 32768.f;
 for(int j = 0; j < bands; j++)
  for(int c = 0; c < 2; c++) {
   const float e = norm[c][j];
   const float goal = fmaxf(-18.f, .5f * log2f(e) - (float)norm_energy[j] / 16.f);
   const float prediction = p.intra ? 0 : fmaxf(-9.f, s->channel[c].energy[j]) * (21248.f / 32768.f);
   int g = (int)lrintf(goal - prediction - memory[c]);
   g = coarse(r, max(-21, min(17, g)), budget - tell(r), probability[2][p.intra][j]);
   levels[c][j] = prediction + memory[c] + (float)g;
   errors[c][j] = goal - levels[c][j];
   memory[c] += (float)g - beta * (float)g;
  }
 const int reserve = tell(r) + 5 <= budget;
 for(int j = 0; j < bands; j++) {
  int lp = j ? 5 : 4;
  if(tell(r) + lp <= budget - reserve) bit(r, 0, lp);
 }
 if(tell(r) + 4 <= budget) symbol(r, 0, 7, 32);
 for(int j = 0; j < bands; j++)
  if(tellq(r) + 48 < budget * 8) bit(r, 0, 6);
 if(tellq(r) + 48 <= budget * 8) symbol(r, 41, 87, 128);
 struct long_plan pl = allocation(&p, prefer_dual);
 if(p.r.bad) return -3;
 const struct plan *b = &pl.band;
 for(int j = 0; j < bands; j++)
  if(b->fine[j] && tell(r) + 2 * b->fine[j] <= budget)
   for(int c = 0; c < 2; c++) {
    int f = b->fine[j], steps = 1 << f, v = max(0, min(steps - 1, (int)floorf((errors[c][j] + .5f) * (float)steps)));
    float z = ((float)v + .5f) / (float)steps - .5f;
    raw(r, (unsigned)v, f);
    errors[c][j] -= z;
    levels[c][j] += z;
   }
 int bal = b->balance;
 for(int j = 0; j < bands; j++) {
  int t = tellq(r), n = 4 * c_width(j), base = 4 * edge[j];
  if(j) bal -= t;
  struct spec spec = {r, nullptr, budget * 8 - t - 1, band_logn[j], j, 0, 0, 2};
  int q = j < b->coded ? max(0, min(16383, min(spec.room + 1, b->shape[j] + bal / min(3, b->coded - j)))) : 0;
  if(j < b->coded) {
   if(pl.dual) {
    write_part_lm2(&spec, x[0] + base, n, q / 2, 2);
    write_part_lm2(&spec, x[1] + base, n, q / 2, 2);
   } else write_stereo(&spec, x[0] + base, x[1] + base, n, q, 1.f / sqrtf(norm[0][j]), 1.f / sqrtf(norm[1][j]));
  }
  bal += b->shape[j] + t;
 }
 int left = budget - tell(r);
 for(int i = 0; i < 2; i++)
  for(int j = 0; j < bands && left >= 2; j++)
   if(b->prio[j] == i && b->fine[j] < 8) {
    for(int c = 0; c < 2; c++) {
     int up = errors[c][j] >= 0;
     raw(r, (unsigned)up, 1);
     levels[c][j] += ((float)up - .5f) / (float)(1 << (b->fine[j] + 1));
    }
    left -= 2;
   }
 if(!finish(r)) return -4;
 for(int c = 0; c < 2; c++) memcpy(s->channel[c].energy, levels[c], (size_t)bands * sizeof(float));
 s->phase++;
 return size;
}
typedef double wide [[gnu::vector_size(32)]];
typedef int64_t long4 [[gnu::vector_size(32)]];
int no_stereo_10x2(struct no_state *s, const float *in, uint8_t *p, int target) {
 float x[2][2][480], norm[2][2][m];
 for(int j = 0; j < 2; j++) analyze_lm2(s, in + 960 * j, x[j]);
 f8 total = {};
 wide power = {};
 float cross[2] = {};
 for(int band = 0; band < m; band++) {
  const long4 use = {-1, -1, -(band >= 17), -(band >= 19)};
  for(int i = 4; i < 8; i++) total[i] = 1e-20f;
  for(int k = 4 * edge[band]; k < 4 * edge[band + 1]; k++) {
   const f4 v = {x[0][0][k], x[0][1][k], x[1][0][k], x[1][1][k]}, q = v * v;
   const double a = (double)q[0] + (double)q[1], b = (double)q[2] + (double)q[3];
   total += __builtin_shufflevector(q, q, 0, 1, 2, 3, 0, 1, 2, 3);
   for(int j = 0; j < 2; j++) cross[j] += x[j][0][k] * x[j][1][k];
   power += (wide)((long4)(wide){a, b, a + b, a + b} & use);
  }
  for(int i = 0; i < 4; i++) norm[i / 2][i % 2][band] = total[4 + i];
 }
 bool dual[2];
 for(int j = 0; j < 2; j++) dual[j] = total[2 * j] * total[2 * j + 1] > 0.f && cross[j] * cross[j] < .49f * total[2 * j] * total[2 * j + 1];
 const double energy = power[0] + power[1];
 const int bands = power[2] <= .001 * energy ? 17 : power[3] <= .001 * energy ? 19 : m, use = 2 * bands - 12;
 if(use != s->profile) {
  s->phase = 0;
  s->profile = use;
 }
 const int header = (target & 1) ? 1 : 2, each = (target - header) / 2;
 p[0] = (uint8_t)(use << 3 | 4 | (header == 1 ? 1 : 3));
 if(header == 2) p[1] = 2;
 int offset = header, sizes[2] = {each, each};
 const int loud = power[1] > power[0];
 if(target >= 240 && target <= 400 && power[loud] > (double).88f * energy && power[loud] > 1e3) {
  p[0] = (uint8_t)(use << 3 | 7);
  p[1] = 128 | 2;
  sizes[loud] += min(64, 251 - each);
  sizes[1 - loud] = target - 3 - sizes[loud];
  p[2] = (uint8_t)sizes[0];
  offset = 3;
 }
 for(int j = 0; j < 2; j++) {
  int got = encode_lm2(s, x[j], p + offset, sizes[j], bands, dual[j], norm[j]);
  if(got != sizes[j]) return got;
  offset += got;
 }
 return offset;
}
