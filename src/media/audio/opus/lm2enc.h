// SPDX-License-Identifier: Apache-2.0
static int coarse(struct coder *r, int gain, int room, const uint8_t p[2]) {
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
 const f8 count= __builtin_convertvector(y, f8);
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
[[gnu::always_inline]] static inline void putvector(struct coder *r, const float *x, int n, int k, uint32_t total, int rows) {
 union scores size, score;
 union counts y;
 f8 all= {};
 for(int i= 0; i < rows; i++) all+= size.row[i]= (f8)((index8)load8(x + 8 * i) & INT32_MAX & (lanes + 8 * i < n));
 const float l1= sum8(all), scale= l1 > 1e-15f ? ((float)k + .8f * (float)(rows - 1)) / l1 : 0;
 int left= k;
 for(int i= 0; i < rows; i++) {
  y.row[i]= __builtin_convertvector(size.row[i] * scale + .5f, index8);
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
 uint32_t idx= minus.at[n - 1] & 1;
 for(int j= n - 2; j >= 0; j--) {
  const uint32_t *row= urow(n - j);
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
 const uint8_t *cache= bits50 + cacheat[(lm + 1) * m + s->band];
 if(lm != -1 && n > 2 && b > cache[cache[0]] + 12) {
  const int half= n / 2;
  int top= s->logn + (lm - 1) * 8;
  int lev= anglvl(b, top, 2 * half - 1, top / 2 - 4), t= tellq(s->r), theta= 0;
  if(lev > 1) {
   theta= max(0, min(lev, (int)rintf((float)lev * angleof(dot(x, x, half), dot(x + half, x + half, half)))));
   int h= lev / 2 + 1, tot= h * h, y= min(theta, lev - theta), lo= y * (y + 1) / 2;
   if(theta >= h) lo= tot - lo - y - 1;
   symbol(s->r, (uint32_t)lo, (uint32_t)(lo + y + 1), (uint32_t)tot);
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
  uint32_t v= urow(n)[k] + urow(n)[k + 1];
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
  symbol(s->r, (uint32_t)low, (uint32_t)(low + (theta <= h ? 3 : 1)), (uint32_t)(4 * h + 3));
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
  const f8 u= y - .85f * __builtin_shufflevector(last, y, 6, 7, 8, 9, 10, 11, 12, 13), v= z - .85f * __builtin_shufflevector(y, z, 6, 7, 8, 9, 10, 11, 12, 13);
  store8(a[0] + i / 2, __builtin_shufflevector(u, v, 0, 2, 4, 6, 8, 10, 12, 14));
  store8(a[1] + i / 2, __builtin_shufflevector(u, v, 1, 3, 5, 7, 9, 11, 13, 15));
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
 return __builtin_convertvector(whole, f8) + sum * m;
}
static void encodelm2(struct nostate *s, float x[2][480], uint8_t *out, int size, int bands, bool wantdual, const float norm[2][24]) {
 struct prefix p= {.r= {.dst= out, .size= size, .used= 33, .hold= -1, .r= 0x80000000}, .bands= bands, .channels= 2, .lm= 2, .intra= (s->phase & 3) == 0, .trim= 5};
 struct coder *r= &p.r;
 const int budget= 8 * size;
 memset(out, 0, (size_t)size);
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
 for(int c= 0; c < 2; c++) memcpy(s->channel[c].energy, levels[c], (size_t)bands * sizeof(float));
 s->phase++;
}
int packduo(struct nostate *s, const float *in, uint8_t *p, int target) {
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
 const int bands= high[0] + high[1] <= .001f * energy ? 17 : high[1] <= .001f * energy ? 19 : m, use= 2 * bands - 12;
 if(use != s->profile) {
  s->phase= 0;
  s->profile= use;
 }
 const int header= (target & 1) ? 1 : 2, each= (target - header) / 2;
 p[0]= (uint8_t)(use << 3 | 4 | (header == 1 ? 1 : 3));
 if(header == 2) p[1]= 2;
 int offset= header, sizes[2]= {each, each};
 const int loud= power[1] > power[0];
 if(target >= 240 && target <= 400 && power[loud] > .88f * energy && power[loud] > 1e3f) {
  p[0]= (uint8_t)(use << 3 | 7);
  p[1]= 128 | 2;
  sizes[loud]+= min(64, 251 - each);
  sizes[1 - loud]= target - 3 - sizes[loud];
  p[2]= (uint8_t)sizes[0];
  offset= 3;
 }
 for(int j= 0; j < 2; j++) {
  encodelm2(s, x[j], p + offset, sizes[j], bands, dual[j], norm[j]);
  offset+= sizes[j];
 }
 return offset;
}
