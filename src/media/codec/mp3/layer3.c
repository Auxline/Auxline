// SPDX-License-Identifier: Apache-2.0
#include "layer3.h"
#include "../../audio/vec.h"
#include <stddef.h>
#include <string.h>
#include <threads.h>
static constexpr int reservoirmax = 511;
static constexpr int hdrsize = 4;
static constexpr int synrow = 2 * (15 + 36 + 2);
static constexpr float pcmscale = 1.f / 32768.f;
#define headmono(h) ((h[3] & 0xC0) == 0xC0)
#define headrateidx(h) ((h[2] >> 2) & 3)
#define mp3min(a, b) ((a) > (b) ? (b) : (a))
static f8 loadlr(const float *lo, const float *hi) {
 f8 v;
 memcpy(&v, lo, 4 * sizeof(float));
 memcpy((float *)&v + 4, hi, 4 * sizeof(float));
 return v;
}
static void storelr(float *lo, float *hi, f8 v) {
 memcpy(lo, &v, 4 * sizeof(float));
 memcpy(hi, (float *)&v + 4, 4 * sizeof(float));
}
typedef struct {
 const uint8_t *buf;
 int pos, limit;
} bitstream;
typedef struct {
 const uint8_t *sfbtab;
 uint16_t part23, bigvalues, sfcompress;
 uint8_t globalgain, blockkind, mixedblock, nlong, nshort;
 uint8_t tableselect[3], regioncount[3], subgain[3];
 uint8_t preflag, scalefacscale, count1table, scfsi;
} granule;
typedef struct {
 bitstream bs;
 uint8_t maindata[reservoirmax + 2304];
 granule grinfo[4];
 float grbuf[2][576], scf[40], syn[32][synrow];
 uint8_t istpos[2][39];
} mp3tmp;
static void bsinit(bitstream *bs, const uint8_t *data, int bytes) {
 bs->buf = data;
 bs->pos = 0;
 bs->limit = bytes * 8;
}
static uint32_t getbits(bitstream *bs, int n) {
 uint32_t next, cache = 0, s = bs->pos & 7;
 int shl = n + (int)s;
 const uint8_t *p = bs->buf + (bs->pos >> 3);
 if((bs->pos += n) > bs->limit) return 0;
 next = *p++ & (255 >> s);
 while((shl -= 8) > 0) {
  cache |= next << shl;
  next = *p++;
 }
 return cache | (next >> -shl);
}
static int headvalid(const uint8_t *h) { return h[0] == 0xff && (h[1] & 0xFE) == 0xfa && h[2] >> 4 && ((h[2] >> 4) != 15) && (headrateidx(h) != 3); }
static int headsame(const uint8_t *h1, const uint8_t *h2) { return headvalid(h2) && !((h1[1] ^ h2[1]) & 0xFE) && !((h1[2] ^ h2[2]) & 0x0C); }
static unsigned headkbps(const uint8_t *h) {
 static const uint16_t rates[15] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
 return rates[h[2] >> 4];
}
static unsigned headrate(const uint8_t *h) { return ((const unsigned[]){44100, 48000, 32000})[headrateidx(h)]; }
static int headbytes(const uint8_t *h) { return (int)(1152 * headkbps(h) * 125 / headrate(h)); }
static int headpad(const uint8_t *h) { return h[2] >> 1 & 1; }
static int l3side(bitstream *bs, granule *gr, const uint8_t *hdr) {
 static const uint8_t scflong[3][23] = {{4, 4, 4, 4, 4, 4, 6, 6, 8, 8, 10, 12, 16, 20, 24, 28, 34, 42, 50, 54, 76, 158, 0},
                                        {4, 4, 4, 4, 4, 4, 6, 6, 6, 8, 10, 12, 16, 18, 22, 28, 34, 40, 46, 54, 54, 192, 0},
                                        {4, 4, 4, 4, 4, 4, 6, 6, 8, 10, 12, 16, 20, 24, 30, 38, 46, 56, 68, 84, 102, 26, 0}};
 static const uint8_t scfshort[3][40] = {
 {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 6, 6, 6, 8, 8, 8, 10, 10, 10, 12, 12, 12, 14, 14, 14, 18, 18, 18, 22, 22, 22, 30, 30, 30, 56, 56, 56, 0},
 {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 6, 6, 6, 6, 6, 6, 10, 10, 10, 12, 12, 12, 14, 14, 14, 16, 16, 16, 20, 20, 20, 26, 26, 26, 66, 66, 66, 0},
 {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 6, 6, 6, 8, 8, 8, 12, 12, 12, 16, 16, 16, 20, 20, 20, 26, 26, 26, 34, 34, 34, 42, 42, 42, 12, 12, 12, 0}};
 static const uint8_t scfmixed[3][40] = {
 {4, 4, 4, 4, 4, 4, 6, 6, 4, 4, 4, 6, 6, 6, 8, 8, 8, 10, 10, 10, 12, 12, 12, 14, 14, 14, 18, 18, 18, 22, 22, 22, 30, 30, 30, 56, 56, 56, 0},
 {4, 4, 4, 4, 4, 4, 6, 6, 4, 4, 4, 6, 6, 6, 6, 6, 6, 10, 10, 10, 12, 12, 12, 14, 14, 14, 16, 16, 16, 20, 20, 20, 26, 26, 26, 66, 66, 66, 0},
 {4, 4, 4, 4, 4, 4, 6, 6, 4, 4, 4, 6, 6, 6, 8, 8, 8, 12, 12, 12, 16, 16, 16, 20, 20, 20, 26, 26, 26, 34, 34, 34, 42, 42, 42, 12, 12, 12, 0}};
 unsigned tables, scfsi = 0;
 int mainbegin, part23sum = 0;
 int grcount = headmono(hdr) ? 2 : 4;
 const int sridx = headrateidx(hdr);
 mainbegin = (int)getbits(bs, 9);
 scfsi = getbits(bs, 7 + grcount);
 do {
  if(headmono(hdr)) scfsi <<= 4;
  gr->part23 = (uint16_t)getbits(bs, 12);
  part23sum += gr->part23;
  gr->bigvalues = (uint16_t)getbits(bs, 9);
  if(gr->bigvalues > 288) return -1;
  gr->globalgain = (uint8_t)getbits(bs, 8);
  gr->sfcompress = (uint16_t)getbits(bs, 4);
  gr->sfbtab = scflong[sridx];
  gr->nlong = 22;
  gr->nshort = 0;
  if(getbits(bs, 1)) {
   gr->blockkind = (uint8_t)getbits(bs, 2);
   if(!gr->blockkind) return -1;
   gr->mixedblock = (uint8_t)getbits(bs, 1);
   gr->regioncount[0] = 7;
   gr->regioncount[1] = 255;
   if(gr->blockkind == 2) {
    scfsi &= 0x0F0F;
    if(!gr->mixedblock) {
     gr->regioncount[0] = 8;
     gr->sfbtab = scfshort[sridx];
     gr->nlong = 0;
     gr->nshort = 39;
    } else {
     gr->sfbtab = scfmixed[sridx];
     gr->nlong = 8;
     gr->nshort = 30;
    }
   }
   tables = getbits(bs, 10);
   tables <<= 5;
   gr->subgain[0] = (uint8_t)getbits(bs, 3);
   gr->subgain[1] = (uint8_t)getbits(bs, 3);
   gr->subgain[2] = (uint8_t)getbits(bs, 3);
  } else {
   gr->blockkind = 0;
   gr->mixedblock = 0;
   tables = getbits(bs, 15);
   gr->regioncount[0] = (uint8_t)getbits(bs, 4);
   gr->regioncount[1] = (uint8_t)getbits(bs, 3);
   gr->regioncount[2] = 255;
  }
  gr->tableselect[0] = (uint8_t)(tables >> 10);
  gr->tableselect[1] = (uint8_t)((tables >> 5) & 31);
  gr->tableselect[2] = (uint8_t)(tables & 31);
  gr->preflag = (uint8_t)getbits(bs, 1);
  gr->scalefacscale = (uint8_t)getbits(bs, 1);
  gr->count1table = (uint8_t)getbits(bs, 1);
  gr->scfsi = (uint8_t)((scfsi >> 12) & 15);
  scfsi <<= 4;
  gr++;
 } while(--grcount);
 if(part23sum + bs->pos > bs->limit + mainbegin * 8) return -1;
 return mainbegin;
}
static void l3getscales(uint8_t *scf, uint8_t *istpos, const uint8_t *scfsize, const uint8_t *scfcount, bitstream *bitbuf, int scfsi) {
 int i, k;
 for(i = 0; i < 4; i++, scfsi *= 2) {
  int cnt = scfcount[i];
  if(scfsi & 8) {
   memcpy(scf, istpos, (size_t)cnt);
  } else {
   int bits = scfsize[i];
   if(!bits) {
    memset(scf, 0, (size_t)cnt);
    memset(istpos, 0, (size_t)cnt);
   } else {
    for(k = 0; k < cnt; k++) scf[k] = istpos[k] = (uint8_t)getbits(bitbuf, bits);
   }
  }
  istpos += cnt;
  scf += cnt;
 }
 scf[0] = scf[1] = scf[2] = 0;
}
static float l3ldexp(float y, int expq2) {
 int e;
 do {
  e = mp3min(30 * 4, expq2);
  y *= ((const float[]){9.31322575e-10f, 7.83145814e-10f, 6.58544508e-10f, 5.53767716e-10f})[e & 3] * (float)(1 << 30 >> (e >> 2));
 } while((expq2 -= e) > 0);
 return y;
}
static void l3scales(const uint8_t *hdr, uint8_t *istpos, bitstream *bs, const granule *gr, float *scf) {
 static const uint8_t scfparts[3][4] = {{6, 5, 5, 5}, {8, 9, 6, 12}, {9, 9, 6, 12}};
 const uint8_t *scfsplit = scfparts[!!gr->nshort + !gr->nlong];
 uint8_t scfsize[4], iscf[40];
 int i, scfshift = gr->scalefacscale + 1, gainexp;
 float gain;
 static const uint8_t scfcdecode[16] = {0, 1, 2, 3, 12, 5, 6, 7, 9, 10, 11, 13, 14, 15, 18, 19};
 const int part = scfcdecode[gr->sfcompress];
 scfsize[1] = scfsize[0] = (uint8_t)(part >> 2);
 scfsize[3] = scfsize[2] = (uint8_t)(part & 3);
 l3getscales(iscf, istpos, scfsize, scfsplit, bs, gr->scfsi);
 if(gr->nshort) {
  int sh = 3 - scfshift;
  if((unsigned)(gr->nlong + gr->nshort) >= sizeof(iscf)) __builtin_unreachable();
  for(i = 0; i < gr->nshort; i += 3) {
   iscf[gr->nlong + i + 0] = (uint8_t)(iscf[gr->nlong + i + 0] + (gr->subgain[0] << sh));
   iscf[gr->nlong + i + 1] = (uint8_t)(iscf[gr->nlong + i + 1] + (gr->subgain[1] << sh));
   iscf[gr->nlong + i + 2] = (uint8_t)(iscf[gr->nlong + i + 2] + (gr->subgain[2] << sh));
  }
 } else if(gr->preflag) {
  static const uint8_t preamp[10] = {1, 1, 1, 1, 2, 2, 3, 3, 3, 2};
  for(i = 0; i < 10; i++) iscf[11 + i] += preamp[i];
 }
 gainexp = gr->globalgain - 214 - (((hdr[3] & 0xE0) == 0x60) ? 2 : 0);
 gain = l3ldexp(2048, 44 - gainexp);
 for(i = 0; i < (int)(gr->nlong + gr->nshort); i++) scf[i] = l3ldexp(gain, iscf[i] << scfshift);
}
static const float pow43table[129 + 16] = {
0,           -1,          -2.519842f,  -4.326749f,  -6.349604f,  -8.549880f,  -10.902724f, -13.390518f, -16.000000f, -18.720754f, -21.544347f, -24.463781f, -27.473142f,
-30.567351f, -33.741992f, -36.993181f, 0,           1,           2.519842f,   4.326749f,   6.349604f,   8.549880f,   10.902724f,  13.390518f,  16.000000f,  18.720754f,
21.544347f,  24.463781f,  27.473142f,  30.567351f,  33.741992f,  36.993181f,  40.317474f,  43.711787f,  47.173345f,  50.699631f,  54.288352f,  57.937408f,  61.644865f,
65.408941f,  69.227979f,  73.100443f,  77.024898f,  81.000000f,  85.024491f,  89.097188f,  93.216975f,  97.382800f,  101.593667f, 105.848633f, 110.146801f, 114.487321f,
118.869381f, 123.292209f, 127.755065f, 132.257246f, 136.798076f, 141.376907f, 145.993119f, 150.646117f, 155.335327f, 160.060199f, 164.820202f, 169.614826f, 174.443577f,
179.305980f, 184.201575f, 189.129918f, 194.090580f, 199.083145f, 204.107210f, 209.162385f, 214.248292f, 219.364564f, 224.510845f, 229.686789f, 234.892058f, 240.126328f,
245.389280f, 250.680604f, 256.000000f, 261.347174f, 266.721841f, 272.123723f, 277.552547f, 283.008049f, 288.489971f, 293.998060f, 299.532071f, 305.091761f, 310.676898f,
316.287249f, 321.922592f, 327.582707f, 333.267377f, 338.976394f, 344.709550f, 350.466646f, 356.247482f, 362.051866f, 367.879608f, 373.730522f, 379.604427f, 385.501143f,
391.420496f, 397.362314f, 403.326427f, 409.312672f, 415.320884f, 421.350905f, 427.402579f, 433.475750f, 439.570269f, 445.685987f, 451.822757f, 457.980436f, 464.158883f,
470.357960f, 476.577530f, 482.817459f, 489.077615f, 495.357868f, 501.658090f, 507.978156f, 514.317941f, 520.677324f, 527.056184f, 533.454404f, 539.871867f, 546.308458f,
552.764065f, 559.238575f, 565.731879f, 572.243870f, 578.774440f, 585.323483f, 591.890898f, 598.476581f, 605.080431f, 611.702349f, 618.342238f, 625.000000f, 631.675540f,
638.368763f, 645.079578f};
static float l3pow43(int x) {
 float frac;
 int sign, mult = 256;
 if(x < 129) return pow43table[16 + x];
 if(x < 1024) {
  mult = 16;
  x <<= 3;
 }
 sign = 2 * x & 64;
 frac = (float)((x & 63) - sign) / (float)((x & ~63) + sign);
 return pow43table[16 + ((x + sign) >> 6)] * (1.f + frac * ((4.f / 3) + frac * (2.f / 9))) * (float)mult;
}
static uint16_t quick[16][2048];
static const uint16_t *books[16],
codes[] = {
0,    785,  784,  513,  256,  1570, 1568, 1313, 1298, 1282, 785,  784,  769,  256,  1570, 1568, 1313, 1298, 1282, 769,  529,  528,  512,  2099, 2098, 1827, 1555, 1841, 1840, 1795,
1826, 1569, 1554, 1568, 1538, 785,  784,  769,  256,  1843, 1840, 1586, 1571, 1539, 1329, 1299, 1314, 1312, 1057, 1042, 1026, 784,  529,  769,  768,  2645, 2644, 2629, 2613, 2387,
2372, 2386, 2341, 2129, 2069, 2384, 2371, 2053, 2356, 2355, 2114, 2084, 1857, 1812, 1796, 2112, 2098, 2083, 2096, 1841, 1811, 1795, 1826, 1569, 1298, 1568, 1538, 1041, 784,  769,
256,  2901, 2885, 2644, 2357, 2643, 2628, 2386, 2341, 2384, 2129, 2069, 2371, 2356, 2309, 2355, 2114, 2084, 2113, 1812, 2112, 2052, 2098, 2083, 2097, 2067, 2096, 2051, 1570, 1568,
1538, 1057, 1042, 529,  784,  769,  512,  2389, 2388, 2131, 2101, 2373, 2384, 2116, 2130, 2085, 2129, 1813, 1859, 1844, 2053, 2112, 1858, 1828, 1843, 1796, 1601, 1556, 1586, 1571,
1329, 1299, 1584, 1539, 1314, 1312, 1057, 1042, 1026, 785,  784,  769,  768,  2935, 2934, 2919, 2933, 2903, 2918, 2676, 2631, 2661, 2646, 2675, 2615, 2660, 2901, 2885, 2614, 2418,
2343, 2630, 2672, 2311, 2342, 2644, 2643, 2400, 2613, 2628, 2161, 2071, 2403, 2402, 2642, 2597, 2385, 2325, 2627, 2612, 2145, 2070, 2054, 2384, 2309, 2370, 2340, 2355, 2368, 2113,
2068, 2052, 2098, 2083, 2096, 1841, 1811, 1795, 1826, 1569, 1554, 1568, 1538, 1041, 784,  769,  256,  2679, 2678, 2663, 2647, 2662, 2676, 2631, 2933, 2901, 2661, 2646, 2419, 2359,
2404, 2644, 2629, 2643, 2613, 2162, 2087, 2374, 2416, 1815, 2161, 2055, 2147, 2102, 2054, 2372, 2386, 2341, 2384, 2129, 1830, 2146, 2144, 1889, 1814, 2069, 2115, 2053, 2356, 2355,
2114, 2084, 2113, 2068, 2112, 2052, 1842, 1827, 1585, 1555, 1840, 1795, 1570, 1298, 1057, 1312, 1282, 785,  784,  769,  512,  2679, 2678, 2407, 2421, 2391, 2406, 2420, 2375, 2390,
2149, 2163, 2359, 2389, 2162, 2087, 2148, 2118, 2161, 2071, 2416, 2311, 2147, 2102, 2132, 2117, 2116, 2400, 2384, 1890, 1830, 1814, 2145, 2054, 2131, 2101, 2130, 2085, 1873, 1813,
1859, 1844, 2053, 2112, 1858, 1828, 1857, 1587, 1556, 1586, 1571, 1796, 1840, 1539, 1329, 1299, 1314, 1057, 1042, 1312, 1282, 1024, 785,  784,  769,  5103, 5071, 4831, 4574, 4351,
4350, 4349, 4334, 4348, 4333, 4347, 4287, 4332, 4301, 4602, 4510, 4046, 4061, 4271, 4316, 4075, 4030, 4089, 3999, 4014, 4059, 4029, 4088, 3983, 4044, 4330, 4329, 4072, 4343, 4327,
3711, 3757, 4058, 4043, 4028, 3951, 3830, 3726, 3829, 3801, 3741, 3679, 3710, 3786, 3771, 3828, 3663, 4012, 3950, 3647, 3571, 3800, 3725, 3570, 3375, 3814, 3785, 3568, 3740, 3813,
3514, 3799, 3709, 3556, 3724, 3693, 3555, 3483, 3769, 3754, 3313, 3103, 3087, 3499, 3422, 3406, 3528, 3542, 3390, 3118, 3554, 3552, 3297, 3102, 3342, 3541, 3421, 3527, 3452, 3540,
3512, 3467, 3405, 3497, 3482, 3526, 3180, 3283, 3389, 3511, 3282, 3117, 3281, 3195, 3525, 3420, 3481, 3495, 3132, 3450, 3449, 3252, 2845, 3280, 3085, 3240, 3210, 3268, 3148, 3254,
3179, 3011, 3010, 2860, 2997, 3163, 3224, 3009, 2844, 3209, 3264, 2828, 3147, 3238, 3178, 3223, 2995, 2875, 3208, 3237, 2994, 3162, 3222, 2890, 3207, 3192, 2889, 3191, 3175, 2603,
2737, 2587, 2992, 2827, 2921, 2980, 2979, 2874, 2965, 2905, 2722, 2602, 2721, 2586, 2976, 2950, 2570, 2920, 2964, 2617, 2963, 2949, 2904, 2934, 2706, 2601, 2933, 2903, 2691, 2616,
2918, 2932, 2887, 2917, 2902, 2871, 2449, 2329, 2704, 2569, 2692, 2632, 2599, 2916, 2886, 2434, 2344, 2433, 2675, 2674, 2417, 2327, 2645, 2672, 2567, 2659, 2614, 2644, 2629, 2658,
2598, 2643, 2072, 2432, 2312, 2401, 2326, 2400, 2310, 2613, 2628, 2386, 2341, 2384, 2129, 2069, 2371, 2356, 2309, 2370, 2340, 2355, 2113, 1812, 2112, 2052, 2098, 2083, 1841, 1811,
1840, 1795, 1826, 1569, 1554, 1568, 1538, 1041, 1040, 769,  256,  3583, 3582, 3567, 3581, 3310, 3551, 3580, 3535, 3565, 3550, 3579, 3263, 3564, 3534, 3293, 3322, 3247, 3307, 3262,
3292, 3277, 3321, 3231, 3246, 3291, 3261, 3320, 3215, 3276, 3305, 3230, 3319, 3199, 3290, 3245, 3275, 3318, 3562, 3568, 3004, 2927, 3304, 3214, 3317, 3289, 2911, 3047, 2942, 3018,
2988, 3003, 3229, 3288, 3060, 2895, 3059, 2879, 2957, 2926, 3058, 2863, 3302, 3087, 3057, 2847, 3017, 2972, 3045, 3002, 2987, 2910, 3031, 2941, 3044, 2894, 3016, 2956, 3043, 3030,
2925, 2878, 3001, 2971, 3042, 2986, 2862, 3041, 2846, 3296, 3086, 3029, 2909, 3015, 2940, 3028, 3000, 2637, 2955, 2985, 2970, 3014, 2924, 3027, 2621, 2605, 3026, 3024, 2769, 2743,
2683, 2589, 3013, 2829, 2652, 2728, 2698, 2756, 2636, 2742, 2667, 2969, 3008, 2755, 2620, 2727, 2682, 2666, 2828, 2992, 2348, 2754, 2741, 2651, 2753, 2712, 2697, 2588, 2740, 2635,
2726, 2739, 2711, 2363, 2681, 2696, 2738, 2725, 2347, 2650, 2737, 2331, 2571, 2710, 2665, 2724, 2634, 2695, 2680, 2723, 2362, 2453, 2393, 2466, 2346, 2465, 2330, 2720, 2570, 2438,
2408, 2452, 2377, 2451, 2361, 2679, 2704, 2437, 2392, 2450, 2422, 2407, 2345, 2073, 2449, 2313, 2436, 2376, 2421, 2391, 2435, 2360, 2406, 2420, 2178, 2088, 2177, 2072, 2375, 2432,
2312, 2405, 2390, 2419, 2359, 2404, 2162, 2087, 2118, 2161, 2133, 2071, 2416, 2311, 2147, 2102, 2132, 2117, 2146, 2086, 2145, 2400, 2310, 2131, 1814, 2101, 2116, 1874, 1829, 1873,
1813, 2128, 2053, 1859, 1844, 1858, 1828, 1843, 1556, 1857, 1856, 1586, 1571, 1796, 1840, 1585, 1555, 1539, 1314, 1313, 1298, 1312, 1282, 785,  1040, 1025, 768,  3070, 3055, 3069,
3039, 3068, 3023, 3067, 3007, 2810, 2991, 3065, 2975, 2959, 2808, 2807, 2687, 2806, 2671, 2303, 2805, 2655, 2548, 2383, 2367, 2319, 2803, 4332, 4558, 4573, 4077, 3998, 4270, 4253,
3822, 4062, 4030, 3819, 3804, 4045, 4029, 3818, 3788, 4058, 4013, 4071, 4042, 3756, 3996, 4055, 3813, 3547, 2095, 2546, 2544, 2289, 2079, 3561, 3787, 3772, 3816, 3726, 3801, 3710,
3771, 3800, 3725, 3814, 3438, 3529, 3770, 3755, 3678, 3709, 3556, 3662, 3784, 3468, 3555, 3542, 3693, 3769, 3739, 3754, 3358, 3405, 3723, 3738, 3511, 3707, 3597, 3134, 3552, 3342,
3541, 3421, 3527, 3452, 3540, 3512, 3497, 3526, 3436, 3539, 3525, 3420, 3280, 3496, 3466, 3481, 3524, 3435, 3495, 3267, 3509, 3480, 3265, 3084, 3465, 3479, 2862, 3298, 3297, 3133,
3282, 3117, 3101, 3251, 3449, 3464, 3025, 3148, 3254, 3132, 3194, 3010, 3116, 3163, 3100, 3264, 3252, 3147, 3238, 3178, 2875, 3237, 3162, 2994, 2859, 2993, 2843, 3248, 3083, 3222,
3177, 3236, 3146, 3207, 3192, 2874, 3235, 3221, 2978, 3161, 3206, 2842, 3176, 3191, 2889, 3220, 3189, 2934, 2602, 2721, 2976, 2826, 2963, 2873, 2949, 2904, 2706, 2601, 2919, 2960,
2705, 2585, 2825, 2948, 2888, 2903, 2947, 2872, 2918, 2946, 2600, 2932, 2887, 2689, 2584, 2568, 2944, 2917, 2675, 2615, 2902, 2916, 2674, 2599, 2886, 2901, 2672, 2417, 2327, 2567,
2659, 2614, 2644, 2629, 2658, 2342, 2401, 2326, 2656, 2566, 2357, 2643, 2628, 2386, 2341, 2069, 2385, 2384, 2371, 2356, 2309, 2370, 2340, 2355, 2113, 2068, 2368, 2308, 2098, 2083,
1841, 1811, 2096, 2051, 1826, 1569, 1554, 1568, 1538, 1041, 1040, 769,  256,  2302, 2287, 2301, 2271, 2300, 2255, 2299, 2239, 1967, 2298, 2297, 1951, 1935, 2296, 2295, 1919, 2038,
1903, 2037, 1887, 2036, 1871, 2035, 1855, 2034, 1839, 1823, 2289, 2063, 2544, 3054, 3053, 3038, 3052, 3022, 3037, 3051, 3006, 3036, 3021, 3050, 2990, 3035, 3005, 3020, 3049, 2974,
3034, 2989, 3019, 3004, 3048, 2958, 3033, 2973, 3047, 2942, 3018, 1279, 2988, 3003, 3032, 2957, 3296, 3086, 3024, 2670, 3046, 3017, 2716, 2789, 2731, 2654, 3002, 3031, 2685, 2638,
2760, 2700, 3044, 3042, 2787, 2774, 2669, 2622, 2745, 2715, 2730, 2606, 2785, 2590, 2773, 2653, 2759, 2684, 2772, 2744, 2699, 2637, 2729, 2714, 2758, 2668, 2771, 2621, 2770, 2605,
2769, 2743, 2683, 2589, 2757, 2652, 2728, 2698, 2713, 2756, 2636, 2742, 2667, 2829, 3008, 2755, 2620, 2727, 2682, 2754, 2604, 2741, 2651, 2753, 2712, 2697, 2588, 2740, 2828, 2992,
2739, 2827, 2976, 2721, 2379, 2726, 2666, 2711, 2681, 2826, 2960, 2569, 2363, 2440, 2738, 2725, 2347, 2650, 2737, 2587, 2710, 2409, 2378, 2724, 2695, 2424, 2467, 2362, 2453, 2393,
2466, 2346, 2330, 2438, 2408, 2423, 2452, 2377, 2451, 2361, 2437, 2392, 2450, 2422, 2407, 2345, 2449, 2329, 2436, 2376, 2421, 2391, 2435, 2360, 2406, 2434, 2344, 2433, 2420, 2375,
2328, 2688, 2568, 2405, 2390, 2417, 2672, 2567, 2103, 2419, 2418, 2087, 2148, 2118, 2133, 2071, 2147, 2102, 2132, 2117, 2146, 2086, 2145, 2070, 2400, 2310, 2131, 2101, 2116, 2130,
2085, 2129, 2384, 2309, 1813, 2115, 2100, 1858, 1828, 1843, 1857, 1812, 2112, 2052, 1842, 1827, 1585, 1555, 1840, 1795, 1570, 1313, 1298, 1568, 1538, 1041, 1040, 1025, 1024};
static unsigned pack(unsigned pair, unsigned size) { return pair << 6 | (size + !!(pair & 15) + !!(pair >> 4)); }
static void prepare(void) {
 const uint16_t *code = codes;
 for(size_t book = 0; book < _Countof(books); ++book) {
  books[book] = code;
  for(uint32_t at = 0; at < 1U << 19; at += 1U << 19 >> (*code++ >> 8)) {
   const unsigned size = *code >> 8;
   for(uint32_t i = 0; size <= 11 && i < 2048U >> size; ++i) quick[book][(at >> 8) + i] = (uint16_t)pack(*code & 255, size);
  }
 }
}
static void l3huffman(float *dst, bitstream *bs, const granule *grinfo, const float *scf, int grlimit) {
 static const uint8_t tab32[] = {130, 162, 193, 209, 44, 28, 76, 140, 9, 9, 9, 9, 9, 9, 9, 9, 190, 254, 222, 238, 126, 94, 157, 157, 109, 61, 173, 205};
 static const uint8_t tab33[] = {252, 236, 220, 204, 188, 172, 156, 140, 124, 108, 92, 76, 60, 44, 28, 12};
 static const uint8_t picks[] = {0, 1, 2, 3, 0, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0, 13, 14, 14, 14, 14, 14, 14, 14, 14, 15, 15, 15, 15, 15, 15, 15, 15};
 static const uint8_t extbits[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6, 8, 10, 13, 4, 5, 6, 7, 8, 9, 11, 13};
#define peekbits(n) (uint32_t)(bscache >> (64 - (n)))
#define flushbits(n) \
 { \
  bscache <<= (n); \
  bscount -= (int)(n); \
 }
#define checkbits \
 { \
  uint64_t next; \
  memcpy(&next, bsnext, sizeof(next)); \
  bscache |= __builtin_bswap64(next) >> bscount; \
  bsnext += (63 - bscount) >> 3; \
  bscount |= 56; \
 }
 float one = 0.0f;
 int ireg = 0, bigvals = grinfo->bigvalues;
 const uint8_t *sfb = grinfo->sfbtab;
 const uint8_t *bsnext = bs->buf + bs->pos / 8;
 uint64_t bscache = 0;
 int pairsleft, np, bscount = 0;
 checkbits;
 flushbits(bs->pos & 7);
 while(bigvals > 0) {
  int tabnum = grinfo->tableselect[ireg];
  int sfbcnt = grinfo->regioncount[ireg++];
  const uint16_t *fast = quick[picks[tabnum]];
  const int linbits = extbits[tabnum];
  do {
   np = *sfb++ / 2;
   pairsleft = mp3min(bigvals, np);
   one = *scf++;
   do {
    unsigned e = fast[peekbits(11)];
    if(!e) {
     const uint16_t *code = books[picks[tabnum]];
     for(uint32_t at = 0; (at += 1U << 19 >> (*code >> 8)) <= peekbits(19);) ++code;
     flushbits(*code >> 8);
     e = pack(*code & 255, 0);
    }
    const unsigned x = e >> 6 & 15, y = e >> 10;
    if(linbits && (x == 15 || y == 15)) {
     flushbits((e & 63) - !!x - !!y);
     for(int j = 0; j < 2; j++) {
      int lsb = (int)(j ? y : x);
      if(lsb == 15) {
       lsb += (int)peekbits(linbits);
       flushbits(linbits);
       dst[j] = one * l3pow43(lsb) * ((int64_t)bscache < 0 ? -1 : 1);
      } else dst[j] = pow43table[16 + lsb - 16 * (int)(bscache >> 63)] * one;
      flushbits(lsb ? 1 : 0);
     }
    } else {
     const uint64_t signs = __builtin_rotateleft64(bscache, e & 63);
     dst[0] = pow43table[16 + x - 16 * (signs >> !!y & 1)] * one;
     dst[1] = pow43table[16 + y - 16 * (signs & 1)] * one;
     flushbits(e & 63);
    }
    dst += 2;
    checkbits;
   } while(--pairsleft);
  } while((bigvals -= np) > 0 && --sfbcnt >= 0);
 }
 for(np = 1 - bigvals;; dst += 4) {
  const uint8_t *bookcount1 = (grinfo->count1table) ? tab33 : tab32;
  int leaf = bookcount1[peekbits(4)];
  if(!(leaf & 8)) leaf = bookcount1[(uint32_t)(leaf >> 3) + (bscache << 4 >> (64 - (leaf & 3)))];
  flushbits(leaf & 7);
  if((bsnext - bs->buf) * 8 - bscount > grlimit) break;
#define deqcount1(s) \
 { \
  int nz = leaf >> (7 - s) & 1; \
  dst[s] = pow43table[16 + nz - 16 * (int)(bscache >> 63)] * one; \
  flushbits(nz) \
 }
  if(!--np) {
   np = *sfb++ / 2;
   if(!np) break;
   one = *scf++;
  }
  deqcount1(0);
  deqcount1(1);
  if(!--np) {
   np = *sfb++ / 2;
   if(!np) break;
   one = *scf++;
  }
  deqcount1(2);
  deqcount1(3);
  checkbits;
 }
 bs->pos = grlimit;
}
static void l3midside(float *left) {
 float *right = left + 576;
 for(int i = 0; i < 576; i += 8) {
  f8 l = load8(left + i), r = load8(right + i);
  store8(left + i, l + r);
  store8(right + i, l - r);
 }
}
static void l3reorder(float *grbuf, const uint8_t *sfb) {
 int i, len;
 float scratch[576], *src = grbuf, *dst = scratch;
 for(; 0 != (len = *sfb); sfb += 3, src += 2 * len) {
  for(i = 0; i < len; i++, src++) {
   *dst++ = src[0 * len];
   *dst++ = src[1 * len];
   *dst++ = src[2 * len];
  }
 }
 memcpy(grbuf, scratch, (size_t)(dst - scratch) * sizeof(float));
}
static void l3antialias(float *grbuf, int nbands) {
 static const f8 aacos = {0.85749293f, 0.88174200f, 0.94962865f, 0.98331459f, 0.99551782f, 0.99916056f, 0.99989920f, 0.99999316f};
 static const f8 aasin = {0.51449576f, 0.47173197f, 0.31337745f, 0.18191320f, 0.09457419f, 0.04096558f, 0.01419856f, 0.00369997f};
 for(; nbands > 0; nbands--, grbuf += 18) {
  f8 up = load8(grbuf + 18), down = load8(grbuf + 10);
  down = __builtin_shufflevector(down, down, 7, 6, 5, 4, 3, 2, 1, 0);
  f8 uc = up * aacos, ds = down * aasin, us = up * aasin, dc = down * aacos;
  store8(grbuf + 18, uc - ds);
  down = us + dc;
  store8(grbuf + 10, __builtin_shufflevector(down, down, 7, 6, 5, 4, 3, 2, 1, 0));
 }
}
static void l3dct9(f8 *y) {
 f8 s0, s1, s2, s3, s4, s5, s6, s7, s8, t0, t2, t4;
 s0 = y[0];
 s2 = y[2];
 s4 = y[4];
 s6 = y[6];
 s8 = y[8];
 t0 = s0 + s6 * 0.5f;
 s0 -= s6;
 t4 = (s4 + s2) * 0.93969262f;
 t2 = (s8 + s2) * 0.76604444f;
 s6 = (s4 - s8) * 0.17364818f;
 s4 += s8 - s2;
 s2 = s0 - s4 * 0.5f;
 y[4] = s4 + s0;
 s8 = t0 - t2 + s6;
 s0 = t0 - t4 + t2;
 s4 = t0 + t4 - s6;
 s1 = y[1];
 s3 = y[3];
 s5 = y[5];
 s7 = y[7];
 s3 *= 0.86602540f;
 t0 = (s5 + s1) * 0.98480775f;
 t4 = (s5 - s7) * 0.34202014f;
 t2 = (s1 + s7) * 0.64278761f;
 s1 = (s1 - s5 - s7) * 0.86602540f;
 s5 = t0 - s3 - t2;
 s7 = t4 - s3 - t0;
 s3 = t4 + s3 - t2;
 y[0] = s4 - s7;
 y[1] = s2 + s1;
 y[2] = s0 - s3;
 y[3] = s8 + s5;
 y[5] = s8 - s5;
 y[6] = s0 + s3;
 y[7] = s2 - s1;
 y[8] = s4 + s7;
}
static void l3imdct36(float *grbuf, float *overlap, const float *window, int nbands) {
 int i, j, k;
 static const float twid9[18] = {0.73727734f, 0.79335334f, 0.84339145f, 0.88701083f, 0.92387953f, 0.95371695f, 0.97629601f, 0.99144486f, 0.99904822f,
                                 0.67559021f, 0.60876143f, 0.53729961f, 0.46174861f, 0.38268343f, 0.30070580f, 0.21643961f, 0.13052619f, 0.04361938f};
 for(j = 0; j < nbands; j += 8) {
  f8 x[18], co[9], si[9], ovl[9], sum;
  float *g[8], *o[8];
  for(k = 0; k < 8; k++) {
   int band = j + (j + k < nbands ? k : k % (nbands - j));
   g[k] = grbuf + 18 * band;
   o[k] = overlap + 9 * band;
  }
  for(i = 0; i < 16; i += 4) {
   for(k = 0; k < 4; k++) x[i + k] = loadlr(g[k] + i, g[k + 4] + i);
   turn4(x + i);
  }
  for(i = 0; i < 8; i += 4) {
   for(k = 0; k < 4; k++) ovl[i + k] = loadlr(o[k] + i, o[k + 4] + i);
   turn4(ovl + i);
  }
  for(k = 0; k < 8; k++) {
   x[16][k] = g[k][16];
   si[0][k] = g[k][17];
   ovl[8][k] = o[k][8];
  }
  co[0] = -x[0];
  for(i = 0; i < 4; i++) {
   si[8 - 2 * i] = x[4 * i + 1] - x[4 * i + 2];
   co[1 + 2 * i] = x[4 * i + 1] + x[4 * i + 2];
   si[7 - 2 * i] = x[4 * i + 4] - x[4 * i + 3];
   co[2 + 2 * i] = -(x[4 * i + 3] + x[4 * i + 4]);
  }
  l3dct9(co);
  l3dct9(si);
  si[1] = -si[1];
  si[3] = -si[3];
  si[5] = -si[5];
  si[7] = -si[7];
  for(i = 0; i < 8; i++) {
   f8 cr = co[i] * twid9[9 + i], sr = si[i] * twid9[i];
   sum = cr + sr;
   f8 ow = ovl[i] * window[i], sw = sum * window[9 + i];
   x[i] = ow - sw;
   ow = ovl[i] * window[9 + i];
   sw = sum * window[i];
   x[17 - i] = ow + sw;
   cr = co[i] * twid9[i];
   sr = si[i] * twid9[9 + i];
   ovl[i] = cr - sr;
  }
  sum = co[8] * twid9[17] + si[8] * twid9[8];
  x[8] = ovl[8] * window[8] - sum * window[17];
  x[9] = ovl[8] * window[17] + sum * window[8];
  ovl[8] = co[8] * twid9[8] - si[8] * twid9[17];
  for(i = 0; i < 16; i += 4) {
   turn4(x + i);
   for(k = 0; k < 4; k++) storelr(g[k] + i, g[k + 4] + i, x[i + k]);
  }
  for(i = 0; i < 8; i += 4) {
   turn4(ovl + i);
   for(k = 0; k < 4; k++) storelr(o[k] + i, o[k + 4] + i, ovl[i + k]);
  }
  for(k = 0; k < 8; k++) {
   g[k][16] = x[16][k];
   g[k][17] = x[17][k];
   o[k][8] = ovl[8][k];
  }
 }
}
static void l3idct3(float x0, float x1, float x2, float *dst) {
 float m1 = x1 * 0.86602540f;
 float a1 = x0 - x2 * 0.5f;
 dst[1] = x0 + x2;
 dst[0] = a1 + m1;
 dst[2] = a1 - m1;
}
static void l3imdct12(float *x, float *dst, float *overlap) {
 static const float twid3[6] = {0.79335334f, 0.92387953f, 0.99144486f, 0.60876143f, 0.38268343f, 0.13052619f};
 float co[3], si[3];
 int i;
 l3idct3(-x[0], x[6] + x[3], x[12] + x[9], co);
 l3idct3(x[15], x[12] - x[9], x[6] - x[3], si);
 si[1] = -si[1];
 for(i = 0; i < 3; i++) {
  float ovl = overlap[i];
  float sum = co[i] * twid3[3 + i] + si[i] * twid3[0 + i];
  overlap[i] = co[i] * twid3[0 + i] - si[i] * twid3[3 + i];
  dst[i] = ovl * twid3[2 - i] - sum * twid3[5 - i];
  dst[5 - i] = ovl * twid3[5 - i] + sum * twid3[2 - i];
 }
}
static void l3short(float *grbuf, float *overlap, int nbands) {
 for(; nbands > 0; nbands--, overlap += 9, grbuf += 18) {
  float tmp[18];
  memcpy(tmp, grbuf, sizeof(tmp));
  memcpy(grbuf, overlap, 6 * sizeof(float));
  l3imdct12(tmp, grbuf + 6, overlap + 6);
  l3imdct12(tmp + 1, grbuf + 12, overlap + 6);
  l3imdct12(tmp + 2, overlap, overlap + 6);
 }
}
static void l3imdct(float *grbuf, float *overlap, unsigned blockkind, unsigned nlongbands) {
 static const float mdctwindow[2][18] = {{0.99904822f, 0.99144486f, 0.97629601f, 0.95371695f, 0.92387953f, 0.88701083f, 0.84339145f, 0.79335334f, 0.73727734f, 0.04361938f,
                                          0.13052619f, 0.21643961f, 0.30070580f, 0.38268343f, 0.46174861f, 0.53729961f, 0.60876143f, 0.67559021f},
                                         {1, 1, 1, 1, 1, 1, 0.99144486f, 0.92387953f, 0.79335334f, 0, 0, 0, 0, 0, 0, 0.13052619f, 0.38268343f, 0.60876143f}};
 if(nlongbands) {
  l3imdct36(grbuf, overlap, mdctwindow[0], (int)nlongbands);
  grbuf += 18 * nlongbands;
  overlap += 9 * nlongbands;
 }
 if(blockkind == 2) l3short(grbuf, overlap, (int)(32 - nlongbands));
 else l3imdct36(grbuf, overlap, mdctwindow[blockkind == 3], (int)(32 - nlongbands));
}
static void l3save(mp3layer *h, mp3tmp *s) {
 int pos = (s->bs.pos + 7) / 8;
 int remains = s->bs.limit / 8 - pos;
 if(remains > reservoirmax) {
  pos += remains - reservoirmax;
  remains = reservoirmax;
 }
 if(remains > 0) memmove(h->reservbuf, s->maindata + pos, (size_t)remains);
 h->reserv = remains;
}
static int l3load(mp3layer *h, bitstream *bs, mp3tmp *s, int mainbegin) {
 int framebytes = (bs->limit - bs->pos) / 8;
 int byteshave = mp3min(h->reserv, mainbegin);
 memcpy(s->maindata, h->reservbuf + h->reserv - byteshave, (size_t)byteshave);
 memcpy(s->maindata + byteshave, bs->buf + bs->pos / 8, (size_t)framebytes);
 bsinit(&s->bs, s->maindata, byteshave + framebytes);
 return h->reserv >= mainbegin;
}
static void l3granule(mp3layer *h, mp3tmp *s, granule *grinfo, int nch) {
 int ch;
 for(ch = 0; ch < nch; ch++) {
  int grlimit = s->bs.pos + grinfo[ch].part23;
  l3scales(h->header, s->istpos[ch], &s->bs, grinfo + ch, s->scf);
  l3huffman(s->grbuf[ch], &s->bs, grinfo + ch, s->scf, grlimit);
 }
 if((h->header[3] & 0xE0) == 0x60) l3midside(s->grbuf[0]);
 for(ch = 0; ch < nch; ch++, grinfo++) {
  int aabands = 31;
  int nlongbands = grinfo->mixedblock ? 2 : 0;
  if(grinfo->nshort) {
   aabands = nlongbands - 1;
   l3reorder(s->grbuf[ch] + nlongbands * 18, grinfo->sfbtab + grinfo->nlong);
  }
  l3antialias(s->grbuf[ch], aabands);
  l3imdct(s->grbuf[ch], h->mdctoverlap[ch], grinfo->blockkind, (unsigned)nlongbands);
 }
}
static f8 mp3pair(const float *left, const float *right, int band) {
 static const f8 flip = {1, 1, -1, -1, 1, 1, -1, -1};
 f8 v = loadlr(left + 18 * band, right + 18 * band);
 v = __builtin_shufflevector(v, v, 0, 4, 1, 5, 2, 6, 3, 7);
 return band & 1 ? v * flip : v;
}
static void mp3dct2(const float *left, const float *right, float *out) {
 static const float sectable[24] = {10.19000816f, 0.50060302f, 0.50241929f, 3.40760851f, 0.50547093f, 0.52249861f, 2.05778098f, 0.51544732f,
                                    0.56694406f,  1.48416460f, 0.53104258f, 0.64682180f, 1.16943991f, 0.55310392f, 0.78815460f, 0.97256821f,
                                    0.58293498f,  1.06067765f, 0.83934963f, 0.62250412f, 1.72244716f, 0.74453628f, 0.67480832f, 5.10114861f};
 int i, k;
 for(k = 0; k < 18; k += 4) {
  f8 t[4][8], *x;
  float *y = out + 2 * k;
  for(x = t[0], i = 0; i < 8; i++, x++) {
   f8 x0 = mp3pair(left + k, right + k, i);
   f8 x1 = mp3pair(left + k, right + k, 15 - i);
   f8 x2 = mp3pair(left + k, right + k, 16 + i);
   f8 x3 = mp3pair(left + k, right + k, 31 - i);
   f8 t0 = x0 + x3;
   f8 t1 = x1 + x2;
   f8 t2 = (x1 - x2) * sectable[3 * i + 0];
   f8 t3 = (x0 - x3) * sectable[3 * i + 1];
   x[0] = t0 + t1;
   x[8] = (t0 - t1) * sectable[3 * i + 2];
   x[16] = t3 + t2;
   x[24] = (t3 - t2) * sectable[3 * i + 2];
  }
  for(x = t[0], i = 0; i < 4; i++, x += 8) {
   f8 x0 = x[0], x1 = x[1], x2 = x[2], x3 = x[3], x4 = x[4], x5 = x[5], x6 = x[6], x7 = x[7], xt, m;
   xt = x0 - x7;
   x0 = x0 + x7;
   x7 = x1 - x6;
   x1 = x1 + x6;
   x6 = x2 - x5;
   x2 = x2 + x5;
   x5 = x3 - x4;
   x3 = x3 + x4;
   x4 = x0 - x3;
   x0 = x0 + x3;
   x3 = x1 - x2;
   x1 = x1 + x2;
   x[0] = x0 + x1;
   x[4] = (x0 - x1) * 0.70710677f;
   x5 = x5 + x6;
   x6 = (x6 + x7) * 0.70710677f;
   x7 = x7 + xt;
   x3 = (x3 + x4) * 0.70710677f;
   m = x7 * 0.198912367f;
   x5 -= m;
   m = x5 * 0.382683432f;
   x7 += m;
   m = x7 * 0.198912367f;
   x5 -= m;
   x0 = xt - x6;
   xt = xt + x6;
   x[1] = (xt + x7) * 0.50979561f;
   x[2] = (x4 + x3) * 0.54119611f;
   x[3] = (x0 - x5) * 0.60134488f;
   x[5] = (x0 + x5) * 0.89997619f;
   x[6] = (x4 - x3) * 1.30656302f;
   x[7] = (xt - x7) * 2.56291556f;
  }
  for(i = 0; i < 7; i++, y += 4 * synrow) {
   f8 s = t[3][i] + t[3][i + 1];
   store8(y, t[0][i]);
   store8(y + synrow, t[2][i] + s);
   store8(y + 2 * synrow, t[1][i] + t[1][i + 1]);
   store8(y + 3 * synrow, t[2][1 + i] + s);
  }
  store8(y, t[0][7]);
  store8(y + synrow, t[2][7] + t[3][7]);
  store8(y + 2 * synrow, t[1][7]);
  store8(y + 3 * synrow, t[3][7]);
 }
}
static f8 pairsat(const float *pairs, int i) { return load8(pairs + 2 * i); }
static void mp3put(float *pcm, int nch, f8 v) {
 for(int i = 0; i < 4; i++, pcm += 32 * nch) {
  if(nch == 2) memcpy(pcm, (float *)&v + 2 * i, 2 * sizeof(float));
  else pcm[0] = v[2 * i];
 }
}
static void synthmid(float *pcm, int nch, const float *low, const float *mid) {
 f8 a = (pairsat(mid, 14) - pairsat(mid, 0)) * 29, b = pairsat(low, 14) * 104;
 a += (pairsat(mid, 1) + pairsat(mid, 13)) * 213;
 a += (pairsat(mid, 12) - pairsat(mid, 2)) * 459;
 a += (pairsat(mid, 3) + pairsat(mid, 11)) * 2037;
 a += (pairsat(mid, 10) - pairsat(mid, 4)) * 5153;
 a += (pairsat(mid, 5) + pairsat(mid, 9)) * 6574;
 a += (pairsat(mid, 8) - pairsat(mid, 6)) * 37489;
 a += pairsat(mid, 7) * 75038;
 b += pairsat(low, 12) * 1567;
 b += pairsat(low, 10) * 9727;
 b += pairsat(low, 8) * 64019;
 b += pairsat(low, 6) * -9975;
 b += pairsat(low, 4) * -45;
 b += pairsat(low, 2) * 146;
 b += pairsat(low, 0) * -5;
 mp3put(pcm, nch, a * pcmscale);
 mp3put(pcm + 16 * nch, nch, b * pcmscale);
}
static void mp3synth(float syn[32][synrow], int nch, float *pcm) {
 static const float synthwindow[] = {
 -1,   26,   -31,   208,  218,   401,   -519,   2063,  2000, 4788, -5517, 7134, 5959,  35640, -39336, 74992, -1,   24,   -35,   202,  222,   347,   -581,   2080,
 1952, 4425, -5879, 7640, 5288,  33791, -41176, 74856, -1,   21,   -38,   196,  225,   294,   -645,   2087,  1893, 4063, -6237, 8092, 4561,  31947, -43006, 74630,
 -1,   19,   -41,   190,  227,   244,   -711,   2085,  1822, 3705, -6589, 8492, 3776,  30112, -44821, 74313, -1,   17,   -45,   183,  228,   197,   -779,   2075,
 1739, 3351, -6935, 8840, 2935,  28289, -46617, 73908, -1,   16,   -49,   176,  228,   153,   -848,   2057,  1644, 3004, -7271, 9139, 2037,  26482, -48390, 73415,
 -2,   14,   -53,   169,  227,   111,   -919,   2032,  1535, 2663, -7597, 9389, 1082,  24694, -50137, 72835, -2,   13,   -58,   161,  224,   72,    -991,   2001,
 1414, 2330, -7910, 9592, 70,    22929, -51853, 72169, -2,   11,   -63,   154,  221,   36,    -1064,  1962,  1280, 2006, -8209, 9750, -998,  21189, -53534, 71420,
 -2,   10,   -68,   147,  215,   2,     -1137,  1919,  1131, 1692, -8491, 9863, -2122, 19478, -55178, 70590, -3,   9,    -73,   139,  208,   -29,   -1210,  1870,
 970,  1388, -8755, 9935, -3300, 17799, -56778, 69679, -3,   8,    -79,   132,  200,   -57,   -1283,  1817,  794,  1095, -8998, 9966, -4533, 16155, -58333, 68692,
 -4,   7,    -85,   125,  189,   -83,   -1356,  1759,  605,  814,  -9219, 9959, -5818, 14548, -59838, 67629, -4,   7,    -91,   117,  177,   -106,  -1428,  1698,
 402,  545,  -9416, 9916, -7154, 12980, -61289, 66494, -5,   6,    -97,   111,  163,   -127,  -1498,  1634,  185,  288,  -9585, 9838, -8540, 11455, -62684, 65290};
 for(int slot = 0; slot < 36; slot += 4) {
  float *mid = pcm + nch * (32 * slot + 16);
  const float *w = synthwindow;
  synthmid(mid - 16 * nch, nch, syn[0] + 2 * slot, syn[16] + 2 * slot);
  for(int i = 15; i > 0; i--) {
   const float *low = syn[i] + 2 * slot, *high = syn[32 - i] + 2 * slot;
   f8 a = {}, b = {};
   for(int k = 0; k < 8; k += 2, w += 4) {
    f8 z = pairsat(high, 15 - k), y = pairsat(low, k);
    f8 zw = z * w[1], yw = y * w[0];
    b += zw + yw;
    zw = z * w[0];
    yw = y * w[1];
    a += zw - yw;
    z = pairsat(low, 14 - k);
    y = pairsat(high, k + 1);
    zw = z * w[3];
    yw = y * w[2];
    b += zw + yw;
    zw = z * w[2];
    yw = y * w[3];
    a += yw - zw;
   }
   mp3put(mid - nch * i, nch, a * pcmscale);
   mp3put(mid + nch * i, nch, b * pcmscale);
  }
 }
}
static int headnulltag(const uint8_t *hdr, int bytesleft) { return (!hdr[0] && !hdr[1] && !hdr[2] && !hdr[3]) || (bytesleft == 128 && !memcmp(hdr, "TAG", 3)); }
static int mp3match(const uint8_t *hdr, int mp3bytes) {
 int i, nmatch;
 for(i = 0, nmatch = 0; nmatch < 10; nmatch++) {
  i += headbytes(hdr + i) + headpad(hdr + i);
  if(i + hdrsize > mp3bytes || headnulltag(hdr + i, mp3bytes - i)) return nmatch > 0;
  if(!headsame(hdr, hdr + i)) return 0;
 }
 return 1;
}
static int mp3find(const uint8_t *mp3, int mp3bytes, int *framebytes) {
 for(int i = 0; i < mp3bytes - hdrsize; i++, mp3++) {
  if(!headvalid(mp3)) continue;
  *framebytes = headbytes(mp3) + headpad(mp3);
  if((i + *framebytes <= mp3bytes && mp3match(mp3, mp3bytes - i)) || (!i && *framebytes == mp3bytes)) return i;
 }
 *framebytes = 0;
 return mp3bytes;
}
const uint8_t *l3find(const uint8_t *input, int size, l3head *header) {
 int framebytes;
 const uint8_t *h = input + mp3find(input, size, &framebytes);
 if(!framebytes) return nullptr;
 const bool mono = headmono(h);
 *header = (l3head){.framebytes = (uint32_t)framebytes, .samplerate = headrate(h), .channels = mono ? 1 : 2, .sidebytes = mono ? 17 : 32, .crc = !(h[1] & 1)};
 return h;
}
void l3init(mp3layer *dec) {
 static once_flag once = ONCE_FLAG_INIT;
 call_once(&once, prepare);
 dec->header[0] = 0;
}
int l3decode(mp3layer *dec, const uint8_t *mp3, int mp3bytes, float *pcm, l3frame *info) {
 int i = 0, framesize = 0;
 const uint8_t *hdr;
 bitstream bsframe[1];
 mp3tmp scratch;
 memset(scratch.istpos, 0, sizeof(scratch.istpos));
 if(mp3bytes > 4 && dec->header[0] == 0xff && headsame(dec->header, mp3)) {
  framesize = headbytes(mp3) + headpad(mp3);
  if(framesize != mp3bytes) {
   const int rest = mp3bytes - framesize;
   const bool nextframe = rest >= hdrsize && headsame(mp3, mp3 + framesize);
   const bool nexttag = rest >= hdrsize && headnulltag(mp3 + framesize, rest);
   if(!nextframe && !nexttag) framesize = 0;
  }
 }
 if(!framesize) {
  memset(dec, 0, sizeof(mp3layer));
  i = mp3find(mp3, mp3bytes, &framesize);
  if(!framesize) {
   info->framebytes = i;
   return 0;
  }
 }
 hdr = mp3 + i;
 memcpy(dec->header, hdr, hdrsize);
 info->framebytes = i + framesize;
 info->channels = headmono(hdr) ? 1 : 2;
 info->hz = (int)headrate(hdr);
 bsinit(bsframe, hdr + hdrsize, framesize - hdrsize);
 if(!(hdr[1] & 1)) getbits(bsframe, 16);
 int mainbegin = l3side(bsframe, scratch.grinfo, hdr);
 if(mainbegin < 0 || bsframe->pos > bsframe->limit) {
  l3init(dec);
  return 0;
 }
 const int success = l3load(dec, bsframe, &scratch, mainbegin);
 if(success) {
  const int nch = info->channels;
  for(int band = 0; band < 32; band++) memcpy(scratch.syn[band], dec->qmfstate[band], sizeof(dec->qmfstate[band]));
  for(int slot = 0; slot < 36; slot += 18) {
   memset(scratch.grbuf, 0, sizeof(scratch.grbuf));
   l3granule(dec, &scratch, scratch.grinfo + slot / 18 * nch, nch);
   mp3dct2(scratch.grbuf[0], scratch.grbuf[nch - 1], scratch.syn[0] + 2 * (15 + slot));
  }
  mp3synth(scratch.syn, nch, pcm);
  for(int band = 0; band < 32; band++) memcpy(dec->qmfstate[band], scratch.syn[band] + 2 * 36, sizeof(dec->qmfstate[band]));
 }
 l3save(dec, &scratch);
 return success * 1152;
}
