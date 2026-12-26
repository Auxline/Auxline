// SPDX-License-Identifier: Apache-2.0
#include "audio/audio.h"
#include "codec/codec.h"
typedef struct mp3layer {
 float mdctlap[2][9][32];
 float qmfstate[32][15 * 2];
 int reserv;
 unsigned char header[4];
 unsigned char reservbuf[511];
} mp3layer;
typedef struct l3head {
 u32 fbytes, hertz, channels, sidebytes;
 bool crc;
} l3head;
static constexpr int resmax= 511;
static constexpr int hdrsize= 4;
static constexpr int synrow= 2 * (15 + 36 + 2);
#define headmono(h) ((h[3] & 0xC0) == 0xC0)
#define rateidx(h) ((h[2] >> 2) & 3)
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
 const u8 *buf;
 int pos, limit;
} bitstream;
typedef struct {
 const u8 *sfbtab;
 u16 part23, bigvalues, sfcomp;
 u8 ggain, blockkind, mixblock, nlong, nshort;
 u8 tablesel[3], subgain[3];
 u16 regions[3];
 u8 preflag, sfscale, c1table, scfsi;
} granule;
typedef struct {
 bitstream bs;
 u8 maindata[resmax + 2304];
 granule grinfo[4];
 float grbuf[2][584], scf[2][40], syn[32][synrow];
 u8 istpos[2][39];
} mp3tmp;
static void bsinit(bitstream *bs, const u8 *data, int bytes) {
 bs->buf= data;
 bs->pos= 0;
 bs->limit= bytes * 8;
}
static u32 getbits(bitstream *bs, int n) {
 u64 next;
 memcpy(&next, bs->buf + (bs->pos >> 3), sizeof(next));
 next= bswap(next) << (bs->pos & 7);
 bs->pos+= n;
 return (u32)(next >> (64 - n));
}
static int headok(const u8 *h) { return h[0] == 0xff && (h[1] & 0xFE) == 0xfa && h[2] >> 4 && ((h[2] >> 4) != 15) && (rateidx(h) != 3); }
static int headsame(const u8 *h1, const u8 *h2) { return headok(h2) && !((h1[1] ^ h2[1]) & 0xFE) && !((h1[2] ^ h2[2]) & 0x0C); }
static unsigned headkbps(const u8 *h) {
 static const u16 rates[15]= {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
 return rates[h[2] >> 4];
}
static unsigned headrate(const u8 *h) { return ((const unsigned[]){44100, 48000, 32000})[rateidx(h)]; }
static int headbytes(const u8 *h) { return (int)(1152 * headkbps(h) * 125 / headrate(h)) + (h[2] >> 1 & 1); }
static int l3side(bitstream *bs, granule *gr, const u8 *hdr) {
 static const u8 scflong[3][23]= {{4, 4, 4, 4, 4, 4, 6, 6, 8, 8, 10, 12, 16, 20, 24, 28, 34, 42, 50, 54, 76, 158, 0},
                                  {4, 4, 4, 4, 4, 4, 6, 6, 6, 8, 10, 12, 16, 18, 22, 28, 34, 40, 46, 54, 54, 192, 0},
                                  {4, 4, 4, 4, 4, 4, 6, 6, 8, 10, 12, 16, 20, 24, 30, 38, 46, 56, 68, 84, 102, 26, 0}};
 static const u8 scfshort[3][40]= {{4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 6, 6, 6, 8, 8, 8, 10, 10, 10, 12, 12, 12, 14, 14, 14, 18, 18, 18, 22, 22, 22, 30, 30, 30, 56, 56, 56, 0},
                                   {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 6, 6, 6, 6, 6, 6, 10, 10, 10, 12, 12, 12, 14, 14, 14, 16, 16, 16, 20, 20, 20, 26, 26, 26, 66, 66, 66, 0},
                                   {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 6, 6, 6, 8, 8, 8, 12, 12, 12, 16, 16, 16, 20, 20, 20, 26, 26, 26, 34, 34, 34, 42, 42, 42, 12, 12, 12, 0}};
 static const u8 scfmixed[3][40]= {{4, 4, 4, 4, 4, 4, 6, 6, 4, 4, 4, 6, 6, 6, 8, 8, 8, 10, 10, 10, 12, 12, 12, 14, 14, 14, 18, 18, 18, 22, 22, 22, 30, 30, 30, 56, 56, 56, 0},
                                   {4, 4, 4, 4, 4, 4, 6, 6, 4, 4, 4, 6, 6, 6, 6, 6, 6, 10, 10, 10, 12, 12, 12, 14, 14, 14, 16, 16, 16, 20, 20, 20, 26, 26, 26, 66, 66, 66, 0},
                                   {4, 4, 4, 4, 4, 4, 6, 6, 4, 4, 4, 6, 6, 6, 8, 8, 8, 12, 12, 12, 16, 16, 16, 20, 20, 20, 26, 26, 26, 34, 34, 34, 42, 42, 42, 12, 12, 12, 0}};
 unsigned tables, scfsi= 0;
 int last[3];
 int grcount= headmono(hdr) ? 2 : 4;
 const int sridx= rateidx(hdr);
 const int mainbegin= (int)getbits(bs, 9);
 scfsi= getbits(bs, 7 + grcount);
 do {
  if(headmono(hdr)) scfsi<<= 4;
  gr->part23= (u16)getbits(bs, 12);
  gr->bigvalues= (u16)min(288, (int)getbits(bs, 9));
  gr->ggain= (u8)getbits(bs, 8);
  gr->sfcomp= (u16)getbits(bs, 4);
  gr->sfbtab= scflong[sridx];
  gr->nlong= 22;
  gr->nshort= 0;
  if(getbits(bs, 1)) {
   gr->blockkind= (u8)getbits(bs, 2);
   gr->mixblock= (u8)getbits(bs, 1);
   last[0]= 7;
   last[1]= 255;
   if(gr->blockkind == 2) {
    scfsi&= 0x0F0F;
    if(!gr->mixblock) {
     last[0]= 8;
     gr->sfbtab= scfshort[sridx];
     gr->nlong= 0;
     gr->nshort= 39;
    } else {
     gr->sfbtab= scfmixed[sridx];
     gr->nlong= 8;
     gr->nshort= 30;
    }
   }
   tables= getbits(bs, 10) << 5;
   for(int i= 0; i < 3; i++) gr->subgain[i]= (u8)getbits(bs, 3);
  } else {
   gr->blockkind= 0;
   gr->mixblock= 0;
   tables= getbits(bs, 15);
   last[0]= (int)getbits(bs, 4);
   last[1]= (int)getbits(bs, 3);
   last[2]= 255;
  }
  gr->preflag= (u8)getbits(bs, 1);
  gr->sfscale= (u8)getbits(bs, 1);
  gr->c1table= (u8)getbits(bs, 1);
  gr->scfsi= (u8)((scfsi >> 12) & 15);
  scfsi<<= 4;
  const u8 *sfb= gr->sfbtab;
  for(int i= 0, left= gr->bigvalues; i < 3; i++) {
   int pairs= 0;
   for(; pairs < left && last[i] >= 0; last[i]--) pairs+= *sfb++ / 2;
   gr->tablesel[i]= (u8)(tables >> (10 - 5 * i) & 31);
   gr->regions[i]= (u16)min(pairs, left);
   left-= gr->regions[i];
  }
  gr++;
 } while(--grcount);
 return mainbegin;
}
static float falls[261];
static void l3scales(const u8 *hdr, u8 *istpos, bitstream *bs, const granule *gr, float *scf) {
 static const u8 scfparts[3][4]= {{6, 5, 5, 5}, {8, 9, 6, 12}, {9, 9, 6, 12}}, preamp[10]= {1, 1, 1, 1, 2, 2, 3, 3, 3, 2};
 static const u8 scfcdec[16]= {0, 1, 2, 3, 12, 5, 6, 7, 9, 10, 11, 13, 14, 15, 18, 19};
 const int part= scfcdec[gr->sfcomp], shift= gr->sfscale + 1;
 u8 iscf[40]= {}, *to= iscf;
 for(int i= 0; i < 4; i++) {
  const int size= i < 2 ? part >> 2 : part & 3, count= scfparts[!!gr->nshort + !gr->nlong][i];
  if(!(gr->scfsi << i & 8))
   for(int k= 0; k < count; k++) istpos[k]= size ? (u8)getbits(bs, size) : 0;
  memcpy(to, istpos, (uz)count);
  istpos+= count;
  to+= count;
 }
 for(int i= 0; i < gr->nshort; i++) iscf[gr->nlong + i]= (u8)(iscf[gr->nlong + i] + (gr->subgain[i % 3] << (3 - shift)));
 if(gr->preflag && !gr->nshort)
  for(int i= 0; i < 10; i++) iscf[11 + i]+= preamp[i];
 const float gain= .0625f * falls[258 - gr->ggain + ((hdr[3] & 0xE0) == 0x60 ? 2 : 0)];
 for(int i= 0; i < gr->nlong + gr->nshort; i++) scf[i]= gain * falls[iscf[i] << shift];
}
static const float pow43s[129 + 16]= {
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
 int sign, mult= 256;
 if(x < 129) return pow43s[16 + x];
 if(x < 1024) {
  mult= 16;
  x<<= 3;
 }
 sign= 2 * x & 64;
 frac= (float)((x & 63) - sign) / (float)((x & ~63) + sign);
 return pow43s[16 + ((x + sign) >> 6)] * (1.f + frac * ((4.f / 3) + frac * (2.f / 9))) * (float)mult;
}
static i16 quick[10250];
static u16 quads[128];
static u32 flips[256];
static float twos[256][4][2];
static struct book {
 const i16 *fast;
 int shift;
} books[16];
static const u16 codes[]= {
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
static void prepare(void) {
 static const u8 leaves[]= {190, 254, 222, 238, 126, 94, 157, 157, 109, 109, 61, 61, 173, 173, 205, 205, 44, 44, 44, 44, 28, 28, 28, 28, 76, 76, 76, 76, 140, 140, 140, 140,
                            9,   9,   9,   9,   9,   9,  9,   9,   9,   9,   9,  9,  9,   9,   9,   9,   9,  9,  9,  9,  9,  9,  9,  9,  9,  9,  9,  9,  9,   9,   9,   9};
 const u16 *code= codes;
 i16 *fast= quick;
 for(int book= 0; book < 16; book++) {
  const u16 *start= code;
  int width= 1, low;
  for(int at= 0; at < 1 << 19; at+= 1 << 19 >> (*code++ >> 8)) width= max(width, min(10, *code >> 8));
  code= start;
  low= 19 - width;
  for(int at= 0; at < 1 << 19; at+= 1 << 19 >> (*code++ >> 8)) {
   const int size= *code >> 8, x= *code & 15, y= *code >> 4 & 15;
   const bool hard= size > width || (book > 13 && (x == 15 || y == 15));
   if(size > width && at % (1 << low)) continue;
   for(int i= 0; i < max(1, 1 << width >> size); i++) fast[(at >> low) + i]= (i16)(hard ? codes - code : (*code & 255) << 5 | (size + !!x + !!y));
  }
  books[book]= (struct book){fast, 64 - width};
  fast+= 1 << width;
 }
 for(int i= 0; i < 1024; i++) {
  const int x= i >> 2 & 15, y= i >> 6;
  twos[i >> 2][i & 3][0]= pow43s[16 + x - 16 * (i >> !!y & 1)];
  twos[i >> 2][i & 3][1]= pow43s[16 + y - 16 * (i & 1)];
 }
 for(int i= 0; i < 256; i++)
  for(int k= 0, bit= 8; k < 4; k++)
   if(i >> (7 - k) & 1) {
    flips[i]|= (i & bit ? 255U : 1U) << 8 * k;
    bit/= 2;
   }
 for(int i= 0; i < 128; i++) {
  const int leaf= i < 64 ? leaves[i] : 252 - 16 * (i % 64 / 4);
  quads[i]= (u16)((leaf & 240) << 4 | (leaf & 7) << 4 | ((leaf & 7) + __builtin_popcount((unsigned)leaf >> 4)));
 }
 for(int i= 0; i < 261; i++) falls[i]= i < 4 ? ((const float[]){1, .8408964153f, .7071067812f, .5946035575f})[i] : falls[i - 4] / 2;
}
typedef struct {
 const granule *info;
 const u8 *next;
 const i16 *fast;
 u64 cache;
 float *dst, *end;
 int held, wide, region, left, shift;
} reader;
force void take(reader *r, int n) {
 r->cache<<= n;
 r->held-= n;
}
force void refill(reader *r) {
 u64 more;
 memcpy(&more, r->next, sizeof(more));
 r->cache|= bswap(more) >> r->held;
 r->next+= (63 - r->held) >> 3;
 r->held|= 56;
}
[[gnu::noinline, clang::preserve_most]] static int slow(u64 cache, int at, int wide, float *dst, int shift) {
 const u16 *code= codes - at;
 for(u64 end= cache >> shift << (shift - 45); (end+= 1U << 19 >> (*code >> 8)) <= cache >> 45;) ++code;
 int used= *code >> 8;
 for(int k= 0; k < 2; k++) {
  int x= *code >> 4 * k & 15;
  const int more= x == 15 ? wide : 0;
  x+= (int)(cache << used >> 1 >> (63 - more));
  used+= more;
  dst[k]= l3pow43(x) * (float)(1 - 2 * (int)(cache << used >> 63 & (x > 0)));
  used+= x > 0;
 }
 return used;
}
force void two(reader *r) {
 const int e= r->fast[r->cache >> r->shift];
 if(e > 0) [[clang::likely]] {
  memcpy(r->dst, twos[e >> 5][__builtin_rotateleft64(r->cache, e & 31) & 3], 2 * sizeof(float));
  take(r, e & 31);
 } else {
  take(r, slow(r->cache, e, r->wide, r->dst, r->shift));
  refill(r);
 }
 r->dst+= 2;
}
static bool more(reader *r) {
 static const u8 picks[]= {0, 1, 2, 3, 0, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0, 13, 14, 14, 14, 14, 14, 14, 14, 14, 15, 15, 15, 15, 15, 15, 15, 15};
 static const u8 extbits[]= {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 6, 8, 10, 13, 4, 5, 6, 7, 8, 9, 11, 13};
 for(; !r->left && r->region < 3; r->region++) {
  const int table= r->info->tablesel[r->region];
  r->fast= books[picks[table]].fast;
  r->shift= books[picks[table]].shift;
  r->wide= extbits[table];
  r->left= r->info->regions[r->region];
 }
 return r->left;
}
static void readtwos(reader *first, reader *second) {
 while(more(first) && more(second)) {
  reader a= *first, b= *second;
  int n= min(a.left, b.left);
  a.left-= n;
  b.left-= n;
  do {
   two(&a);
   two(&b);
   if(n & 1) {
    refill(&a);
    refill(&b);
   }
  } while(--n);
  *first= a;
  *second= b;
 }
 for(reader *r= more(first) ? first : second; more(r);) {
  reader a= *r;
  do {
   two(&a);
   if(a.left & 1) refill(&a);
  } while(--a.left);
  *r= a;
 }
}
force bool four(reader *r, const u16 *table) {
 typedef i8 byte4 simd(4);
 if(r->dst >= r->end) return false;
 const int leaf= table[r->cache >> 58], size= leaf >> 4 & 15, all= leaf & 15;
 if(r->left < size) return false;
 const f4 v= vconv((byte4)flips[(leaf >> 4 & 240) | (int)(r->cache << size >> 60)], f4);
 memcpy(r->dst, &v, sizeof(v));
 r->dst+= 4;
 r->left-= all;
 take(r, all);
 refill(r);
 return true;
}
static void readfours(reader *first, reader *second, const u16 *one, const u16 *other) {
 reader a= *first, b= *second;
 bool x= true, y= true;
 while(x && y) {
  x= four(&a, one);
  y= four(&b, other);
 }
 while(x) x= four(&a, one);
 while(y) y= four(&b, other);
 first->dst= a.dst;
 second->dst= b.dst;
}
static void l3gain(float *x, const float *scf, const u8 *sfb, int count) {
 const float *end= x + 576;
 f8 first= load8(x);
 for(; count > 0; count-= *sfb, x+= *sfb++) {
  const f8 gain= *scf++ - (f8){}, next= load8(x + *sfb);
  store8(x, first * gain);
  for(int i= 8; i < *sfb; i+= 8) store8(x + i, load8(x + i) * gain);
  first= next;
 }
 for(x+= count; x < end; x+= 8) store8(x, (f8){});
}
static void l3midside(float *left) {
 float *right= left + 584;
 for(int i= 0; i < 576; i+= 8) {
  f8 l= load8(left + i), r= load8(right + i);
  store8(left + i, l + r);
  store8(right + i, l - r);
 }
}
static void l3reorder(float *grbuf, const u8 *sfb) {
 int i, len;
 float scratch[576], *src= grbuf, *dst= scratch;
 for(; 0 != (len= *sfb); sfb+= 3, src+= 2 * len) {
  for(i= 0; i < len; i++, src++) {
   *dst++= src[0 * len];
   *dst++= src[1 * len];
   *dst++= src[2 * len];
  }
 }
 memcpy(grbuf, scratch, (uz)(dst - scratch) * sizeof(float));
}
static void l3alias(float *grbuf, int nbands) {
 static const f8 aacos= {0.85749293f, 0.88174200f, 0.94962865f, 0.98331459f, 0.99551782f, 0.99916056f, 0.99989920f, 0.99999316f};
 static const f8 aasin= {0.51449576f, 0.47173197f, 0.31337745f, 0.18191320f, 0.09457419f, 0.04096558f, 0.01419856f, 0.00369997f};
 for(; nbands > 0; nbands--, grbuf+= 18) {
  f8 up= load8(grbuf + 18), down= load8(grbuf + 10);
  down= shuf(down, down, 7, 6, 5, 4, 3, 2, 1, 0);
  f8 uc= up * aacos, ds= down * aasin, us= up * aasin, dc= down * aacos;
  store8(grbuf + 18, uc - ds);
  down= us + dc;
  store8(grbuf + 10, shuf(down, down, 7, 6, 5, 4, 3, 2, 1, 0));
 }
}
static void l3dct9(f8 *y) {
 f8 s0, s1, s2, s3, s4, s5, s6, s7, s8, t0, t2, t4;
 s0= y[0];
 s2= y[2];
 s4= y[4];
 s6= y[6];
 s8= y[8];
 t0= s0 + s6 * 0.5f;
 s0-= s6;
 t4= (s4 + s2) * 0.93969262f;
 t2= (s8 + s2) * 0.76604444f;
 s6= (s4 - s8) * 0.17364818f;
 s4+= s8 - s2;
 s2= s0 - s4 * 0.5f;
 y[4]= s4 + s0;
 s8= t0 - t2 + s6;
 s0= t0 - t4 + t2;
 s4= t0 + t4 - s6;
 s1= y[1];
 s3= y[3];
 s5= y[5];
 s7= y[7];
 s3*= 0.86602540f;
 t0= (s5 + s1) * 0.98480775f;
 t4= (s5 - s7) * 0.34202014f;
 t2= (s1 + s7) * 0.64278761f;
 s1= (s1 - s5 - s7) * 0.86602540f;
 s5= t0 - s3 - t2;
 s7= t4 - s3 - t0;
 s3= t4 + s3 - t2;
 y[0]= s4 - s7;
 y[1]= s2 + s1;
 y[2]= s0 - s3;
 y[3]= s8 + s5;
 y[5]= s8 - s5;
 y[6]= s0 + s3;
 y[7]= s2 - s1;
 y[8]= s4 + s7;
}
static void l3long(f8 *x, f8 *lap, const float *window) {
 static const float twid9[18]= {0.73727734f, 0.79335334f, 0.84339145f, 0.88701083f, 0.92387953f, 0.95371695f, 0.97629601f, 0.99144486f, 0.99904822f,
                                0.67559021f, 0.60876143f, 0.53729961f, 0.46174861f, 0.38268343f, 0.30070580f, 0.21643961f, 0.13052619f, 0.04361938f};
 f8 co[9]= {-x[0]}, si[9]= {x[17]};
 for(int i= 0; i < 4; i++) {
  si[8 - 2 * i]= x[4 * i + 1] - x[4 * i + 2];
  co[1 + 2 * i]= x[4 * i + 1] + x[4 * i + 2];
  si[7 - 2 * i]= x[4 * i + 4] - x[4 * i + 3];
  co[2 + 2 * i]= -(x[4 * i + 3] + x[4 * i + 4]);
 }
 l3dct9(co);
 l3dct9(si);
 for(int i= 0; i < 9; i++) {
  if(i & 1) si[i]= -si[i];
  const f8 old= lap[i], now= co[i] * twid9[9 + i] + si[i] * twid9[i];
  lap[i]= co[i] * twid9[i] - si[i] * twid9[9 + i];
  x[i]= old * window[i] - now * window[9 + i];
  x[17 - i]= old * window[9 + i] + now * window[i];
 }
}
static void l3idct3(f8 x0, f8 x1, f8 x2, f8 *dst) {
 const f8 m1= x1 * 0.86602540f, a1= x0 - x2 * 0.5f;
 dst[1]= x0 + x2;
 dst[0]= a1 + m1;
 dst[2]= a1 - m1;
}
static void l3imdct12(const f8 *x, f8 *dst, f8 *lap) {
 static const float twid3[6]= {0.79335334f, 0.92387953f, 0.99144486f, 0.60876143f, 0.38268343f, 0.13052619f};
 f8 co[3], si[3];
 l3idct3(-x[0], x[6] + x[3], x[12] + x[9], co);
 l3idct3(x[15], x[12] - x[9], x[6] - x[3], si);
 si[1]= -si[1];
 for(int i= 0; i < 3; i++) {
  const f8 old= lap[i], now= co[i] * twid3[3 + i] + si[i] * twid3[i];
  lap[i]= co[i] * twid3[i] - si[i] * twid3[3 + i];
  dst[i]= old * twid3[2 - i] - now * twid3[5 - i];
  dst[5 - i]= old * twid3[5 - i] + now * twid3[2 - i];
 }
}
static void l3short(f8 *x, f8 *lap) {
 f8 in[18];
 memcpy(in, x, sizeof(in));
 memcpy(x, lap, 6 * sizeof(*x));
 l3imdct12(in, x + 6, lap + 6);
 l3imdct12(in + 1, x + 12, lap + 6);
 l3imdct12(in + 2, lap, lap + 6);
}
static void l3imdct(float *bands, float lap[9][32], int kind, int count) {
 static const float mdctwin[2][18]= {{0.99904822f, 0.99144486f, 0.97629601f, 0.95371695f, 0.92387953f, 0.88701083f, 0.84339145f, 0.79335334f, 0.73727734f, 0.04361938f, 0.13052619f,
                                      0.21643961f, 0.30070580f, 0.38268343f, 0.46174861f, 0.53729961f, 0.60876143f, 0.67559021f},
                                     {1, 1, 1, 1, 1, 1, 0.99144486f, 0.92387953f, 0.79335334f, 0, 0, 0, 0, 0, 0, 0.13052619f, 0.38268343f, 0.60876143f}};
 for(int band= 0; band < count; band+= 8) {
  float *at= bands + 18 * band;
  f8 x[18], old[9], quad[4];
  for(int i= 0; i < 18; i+= i == 12 ? 2 : 4) {
   for(int k= 0; k < 4; k++) x[i + k]= loadlr(at + 18 * k + i, at + 18 * (k + 4) + i);
   turn4(x + i);
  }
  for(int i= 0; i < 9; i++) old[i]= load8(lap[i] + band);
  if(kind == 2) l3short(x, old);
  else l3long(x, old, mdctwin[kind == 3]);
  for(int i= 0; i < 9; i++) store8(lap[i] + band, old[i]);
  for(int i= 0; i < 18; i+= i == 12 ? 2 : 4) {
   memcpy(quad, x + i, sizeof(quad));
   turn4(quad);
   for(int k= 0; k < 4; k++) storelr(at + 18 * k + i, at + 18 * (k + 4) + i, quad[k]);
  }
 }
}
static void l3save(mp3layer *h, mp3tmp *s) {
 int pos= (s->bs.pos + 7) / 8;
 int remains= s->bs.limit / 8 - pos;
 if(remains > resmax) {
  pos+= remains - resmax;
  remains= resmax;
 }
 if(remains > 0) memmove(h->reservbuf, s->maindata + pos, (uz)remains);
 h->reserv= remains;
}
static int l3load(mp3layer *h, bitstream *bs, mp3tmp *s, int mainbegin) {
 int fbytes= (bs->limit - bs->pos) / 8;
 int byteshave= min(h->reserv, mainbegin);
 memcpy(s->maindata, h->reservbuf + h->reserv - byteshave, (uz)byteshave);
 memcpy(s->maindata + byteshave, bs->buf + bs->pos / 8, (uz)fbytes);
 bsinit(&s->bs, s->maindata, byteshave + fbytes);
 return h->reserv >= mainbegin;
}
static void l3granule(mp3layer *h, mp3tmp *s, granule *grinfo, int nch) {
 int ch, limits[2]= {};
 reader r[2]= {[1].region= 3};
 for(ch= 0; ch < nch; ch++) {
  limits[ch]= s->bs.pos + grinfo[ch].part23;
  l3scales(h->header, s->istpos[ch], &s->bs, grinfo + ch, s->scf[ch]);
  r[ch]= (reader){.info= grinfo + ch, .next= s->maindata + s->bs.pos / 8, .dst= s->grbuf[ch], .end= s->grbuf[ch] + 576};
  refill(r + ch);
  take(r + ch, s->bs.pos & 7);
  s->bs.pos= limits[ch];
 }
 readtwos(r, r + 1);
 for(ch= 0; ch < nch; ch++) r[ch].left= limits[ch] - (int)(r[ch].next - s->maindata) * 8 + r[ch].held;
 readfours(r, r + 1, quads + 64 * grinfo[0].c1table, quads + 64 * grinfo[nch - 1].c1table);
 for(ch= 0; ch < nch; ch++) l3gain(s->grbuf[ch], s->scf[ch], grinfo[ch].sfbtab, (int)(r[ch].dst - s->grbuf[ch]));
 if((h->header[3] & 0xE0) == 0x60) l3midside(s->grbuf[0]);
 for(ch= 0; ch < nch; ch++, grinfo++) {
  int aabands= 31;
  int longs= grinfo->mixblock ? 2 : 0;
  if(grinfo->nshort) {
   aabands= longs - 1;
   l3reorder(s->grbuf[ch] + longs * 18, grinfo->sfbtab + grinfo->nlong);
  }
  l3alias(s->grbuf[ch], aabands);
  float low[8 * 18]= {}, lap[9][32];
  if(longs) {
   memcpy(low, s->grbuf[ch], 36 * sizeof(float));
   memcpy(lap, h->mdctlap[ch], sizeof(lap));
   l3imdct(low, lap, 0, 8);
  }
  l3imdct(s->grbuf[ch], h->mdctlap[ch], grinfo->blockkind, 32);
  if(longs) {
   memcpy(s->grbuf[ch], low, 36 * sizeof(float));
   for(int i= 0; i < 9; i++) memcpy(h->mdctlap[ch][i], lap[i], 2 * sizeof(float));
  }
 }
}
static f8 mp3pair(const float *left, const float *right, int band) {
 static const f8 flip= {1, 1, -1, -1, 1, 1, -1, -1};
 f8 v= loadlr(left + 18 * band, right + 18 * band);
 v= shuf(v, v, 0, 4, 1, 5, 2, 6, 3, 7);
 return band & 1 ? v * flip : v;
}
static void mp3dct2(const float *left, const float *right, float *out) {
 static const float sectable[24]= {10.19000816f, 0.50060302f, 0.50241929f, 3.40760851f, 0.50547093f, 0.52249861f, 2.05778098f, 0.51544732f,
                                   0.56694406f,  1.48416460f, 0.53104258f, 0.64682180f, 1.16943991f, 0.55310392f, 0.78815460f, 0.97256821f,
                                   0.58293498f,  1.06067765f, 0.83934963f, 0.62250412f, 1.72244716f, 0.74453628f, 0.67480832f, 5.10114861f};
 int i, k;
 for(k= 0; k < 18; k+= 4) {
  f8 t[4][8], *x;
  float *y= out + 2 * k;
  for(x= t[0], i= 0; i < 8; i++, x++) {
   f8 x0= mp3pair(left + k, right + k, i);
   f8 x1= mp3pair(left + k, right + k, 15 - i);
   f8 x2= mp3pair(left + k, right + k, 16 + i);
   f8 x3= mp3pair(left + k, right + k, 31 - i);
   f8 t0= x0 + x3;
   f8 t1= x1 + x2;
   f8 t2= (x1 - x2) * sectable[3 * i + 0];
   f8 t3= (x0 - x3) * sectable[3 * i + 1];
   x[0]= t0 + t1;
   x[8]= (t0 - t1) * sectable[3 * i + 2];
   x[16]= t3 + t2;
   x[24]= (t3 - t2) * sectable[3 * i + 2];
  }
  for(x= t[0], i= 0; i < 4; i++, x+= 8) {
   f8 x0= x[0], x1= x[1], x2= x[2], x3= x[3], x4= x[4], x5= x[5], x6= x[6], x7= x[7], xt, m;
   xt= x0 - x7;
   x0= x0 + x7;
   x7= x1 - x6;
   x1= x1 + x6;
   x6= x2 - x5;
   x2= x2 + x5;
   x5= x3 - x4;
   x3= x3 + x4;
   x4= x0 - x3;
   x0= x0 + x3;
   x3= x1 - x2;
   x1= x1 + x2;
   x[0]= x0 + x1;
   x[4]= (x0 - x1) * 0.70710677f;
   x5= x5 + x6;
   x6= (x6 + x7) * 0.70710677f;
   x7= x7 + xt;
   x3= (x3 + x4) * 0.70710677f;
   m= x7 * 0.198912367f;
   x5-= m;
   m= x5 * 0.382683432f;
   x7+= m;
   m= x7 * 0.198912367f;
   x5-= m;
   x0= xt - x6;
   xt= xt + x6;
   x[1]= (xt + x7) * 0.50979561f;
   x[2]= (x4 + x3) * 0.54119611f;
   x[3]= (x0 - x5) * 0.60134488f;
   x[5]= (x0 + x5) * 0.89997619f;
   x[6]= (x4 - x3) * 1.30656302f;
   x[7]= (xt - x7) * 2.56291556f;
  }
  for(i= 0; i < 7; i++, y+= 4 * synrow) {
   f8 s= t[3][i] + t[3][i + 1];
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
 for(int i= 0; i < 4; i++, pcm+= 32 * nch)
  if(nch == 2) memcpy(pcm, (float *)&v + 2 * i, 2 * sizeof(float));
  else pcm[0]= v[2 * i];
}
static void synthmid(float *pcm, int nch, const float *low, const float *mid) {
 f8 a= (pairsat(mid, 14) - pairsat(mid, 0)) * 29, b= pairsat(low, 14) * 104;
 a+= (pairsat(mid, 1) + pairsat(mid, 13)) * 213;
 a+= (pairsat(mid, 12) - pairsat(mid, 2)) * 459;
 a+= (pairsat(mid, 3) + pairsat(mid, 11)) * 2037;
 a+= (pairsat(mid, 10) - pairsat(mid, 4)) * 5153;
 a+= (pairsat(mid, 5) + pairsat(mid, 9)) * 6574;
 a+= (pairsat(mid, 8) - pairsat(mid, 6)) * 37489;
 a+= pairsat(mid, 7) * 75038;
 b+= pairsat(low, 12) * 1567;
 b+= pairsat(low, 10) * 9727;
 b+= pairsat(low, 8) * 64019;
 b+= pairsat(low, 6) * -9975;
 b+= pairsat(low, 4) * -45;
 b+= pairsat(low, 2) * 146;
 b+= pairsat(low, 0) * -5;
 mp3put(pcm, nch, a);
 mp3put(pcm + 16 * nch, nch, b);
}
static void mp3synth(float syn[32][synrow], int nch, float *pcm) {
 static const float synthwin[]= {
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
 for(int slot= 0; slot < 36; slot+= 4) {
  float *mid= pcm + nch * (32 * slot + 16);
  const float *w= synthwin;
  synthmid(mid - 16 * nch, nch, syn[0] + 2 * slot, syn[16] + 2 * slot);
  for(int i= 15; i > 0; i--) {
   const float *low= syn[i] + 2 * slot, *high= syn[32 - i] + 2 * slot;
   f8 a[2]= {}, b[2]= {};
   for(int k= 0; k < 8; k+= 2, w+= 4) {
    const f8 p= pairsat(high, 15 - k), q= pairsat(low, k), r= pairsat(low, 14 - k), t= pairsat(high, k + 1);
    a[k / 4]= a[k / 4] + p * w[0] - q * w[1] - r * w[2] + t * w[3];
    b[k / 4]= b[k / 4] + p * w[1] + q * w[0] + r * w[3] + t * w[2];
   }
   mp3put(mid - nch * i, nch, a[0] + a[1]);
   mp3put(mid + nch * i, nch, b[0] + b[1]);
  }
 }
}
static int nulltag(const u8 *hdr, int bytesleft) { return (!hdr[0] && !hdr[1] && !hdr[2] && !hdr[3]) || (bytesleft == 128 && !memcmp(hdr, "TAG", 3)); }
static int mp3match(const u8 *hdr, int mp3bytes) {
 int i, nmatch;
 for(i= 0, nmatch= 0; nmatch < 10; nmatch++) {
  i+= headbytes(hdr + i);
  if(i + hdrsize > mp3bytes || nulltag(hdr + i, mp3bytes - i)) return nmatch > 0;
  if(!headsame(hdr, hdr + i)) return 0;
 }
 return 1;
}
static int mp3find(const u8 *mp3, int mp3bytes, int *fbytes) {
 for(int i= 0; i < mp3bytes - hdrsize; i++, mp3++) {
  if(!headok(mp3)) continue;
  *fbytes= headbytes(mp3);
  if((i + *fbytes <= mp3bytes && mp3match(mp3, mp3bytes - i)) || (!i && *fbytes == mp3bytes)) return i;
 }
 *fbytes= 0;
 return mp3bytes;
}
static const u8 *l3find(const u8 *input, int size, l3head *header) {
 int fbytes;
 const u8 *h= input + mp3find(input, size, &fbytes);
 if(!fbytes) return nullptr;
 const bool mono= headmono(h);
 *header= (l3head){.fbytes= (u32)fbytes, .hertz= headrate(h), .channels= mono ? 1 : 2, .sidebytes= mono ? 17 : 32, .crc= !(h[1] & 1)};
 return h;
}
static void l3init(mp3layer *dec) {
 static onceflag once= {};
 doonce(&once, prepare);
 dec->header[1]= 0;
}
static int l3decode(mp3layer *dec, const u8 *mp3, int mp3bytes, float *pcm, uz *used) {
 int i= 0, framesize= 0;
 const u8 *hdr;
 bitstream bsframe[1];
 mp3tmp scratch;
 memset(scratch.istpos, 0, sizeof(scratch.istpos));
 if(headsame(dec->header, mp3)) {
  framesize= headbytes(mp3);
  const int rest= mp3bytes - framesize;
  if(rest && (rest < hdrsize || (!headsame(mp3, mp3 + framesize) && !nulltag(mp3 + framesize, rest)))) framesize= 0;
 }
 if(!framesize) {
  memset(dec, 0, sizeof(mp3layer));
  i= mp3find(mp3, mp3bytes, &framesize);
  if(!framesize) {
   *used+= (uz)i;
   return -1;
  }
 }
 hdr= mp3 + i;
 memcpy(dec->header, hdr, hdrsize);
 *used+= (uz)(i + framesize);
 bsinit(bsframe, hdr + hdrsize, framesize - hdrsize);
 if(!(hdr[1] & 1)) getbits(bsframe, 16);
 const int mainbegin= l3side(bsframe, scratch.grinfo, hdr);
 const int success= l3load(dec, bsframe, &scratch, mainbegin);
 if(success) {
  const int nch= headmono(hdr) ? 1 : 2;
  for(int band= 0; band < 32; band++) memcpy(scratch.syn[band], dec->qmfstate[band], sizeof(dec->qmfstate[band]));
  for(int slot= 0; slot < 36; slot+= 18) {
   l3granule(dec, &scratch, scratch.grinfo + slot / 18 * nch, nch);
   mp3dct2(scratch.grbuf[0], scratch.grbuf[nch - 1], scratch.syn[0] + 2 * (15 + slot));
  }
  mp3synth(scratch.syn, nch, pcm);
  for(int band= 0; band < 32; band++) memcpy(dec->qmfstate[band], scratch.syn[band] + 2 * 36, sizeof(dec->qmfstate[band]));
 }
 l3save(dec, &scratch);
 return success * 1152;
}
enum { step= 1152 };
typedef struct mp3 {
 pcmfeed pcm;
 mediain *io;
 u64 lead, frame, begin;
 uz have, used;
 u32 bps;
 bool eof;
 mp3layer layer3;
 u8 input[3072];
} mp3;
static mstatus fill(mp3 *m, uz wanted) {
 if(m->have - m->used >= wanted) return mediaok;
 memmove(m->input, m->input + m->used, m->have - m->used);
 m->have-= m->used;
 m->used= 0;
 while(m->have < wanted && !m->eof) {
  uz n= 0;
  const mstatus status= m->io->ops->read(m->io, m->input + m->have, sizeof(m->input) - m->have, &n);
  if(status == mediaeof) m->eof= true;
  else if(status != mediaok) return status;
  m->have+= n;
 }
 return mediaok;
}
static mstatus go(mp3 *m, u64 at) {
 m->have= m->used= 0;
 m->eof= false;
 return ioseek(m->io, at);
}
static mstatus mp3jump(void *state, u64 sample) {
 mp3 *m= state;
 const u64 target= (m->lead + sample) / step, frame= target > 8 ? target - 8 : 0;
 const u64 at= m->begin + frame * step * m->bps / m->pcm.rate;
 m->frame= frame;
 l3init(&m->layer3);
 return go(m, frame ? at - 1 : at);
}
static mstatus mp3more(void *state, float *out, i64 *at, uz *frames) {
 mp3 *m= state;
 for(;;) {
  const mstatus status= fill(m, 2888);
  if(status != mediaok) return status;
  const uz left= m->have - m->used;
  if(!left) return mediaeof;
  const int got= l3decode(&m->layer3, m->input + m->used, (int)left, out, &m->used);
  if(got < 0) continue;
  if(!got) memset(out, 0, step * m->pcm.channels * sizeof(float));
  *at= (i64)(m->frame++ * step) - (i64)m->lead;
  *frames= step;
  return mediaok;
 }
}
static bool readtag(const u8 *p, const l3head *h, u64 *frames, u64 *delay, u64 *trim) {
 uz at= 4U + (h->crc ? 2 : 0) + h->sidebytes;
 *delay= 0;
 *trim= 529;
 if(memcmp(p + at, "Xing", 4) && memcmp(p + at, "Info", 4)) return false;
 const u32 flags= readbe32(p + at + 4);
 at+= 8;
 if(flags & 1) *frames= readbe32(p + at);
 at+= (flags & 1 ? 4 : 0) + (flags & 2 ? 4 : 0) + (flags & 4 ? 100 : 0) + (flags & 8 ? 4 : 0);
 if(!memcmp(p + at, "LAME", 4) || !memcmp(p + at, "Lavc", 4)) {
  const u32 gapless= readbe32(p + at + 20) & 0xffffff;
  *delay= gapless >> 12;
  *trim= *delay + (gapless & 0xfff);
 }
 return true;
}
static mstatus mp3open(void *state, const demuxin *source, mediainfo *info) {
 mp3 *m= state;
 m->io= source->io;
 mstatus status= fill(m, 10);
 const u8 *p= m->input;
 u64 tag= !memcmp(p, "ID3", 3) ? 10 + ((p[6] & 127U) << 21 | (p[7] & 127U) << 14 | (p[8] & 127U) << 7 | (p[9] & 127U)) + (p[5] & 16 ? 10 : 0) : 0;
 if(status == mediaok && tag) status= go(m, tag);
 if(status == mediaok) status= fill(m, sizeof(m->input));
 if(status != mediaok) return status;
 l3head h;
 const u8 *frame= l3find(m->input, (int)m->have, &h);
 if(!frame) return nosource;
 m->used= (uz)(frame - m->input);
 m->pcm= (pcmfeed){.rate= h.hertz, .channels= h.channels, .most= step * 2, .jump= mp3jump, .more= mp3more};
 l3init(&m->layer3);
 u64 frames= 0, delay= 0, trim= 0;
 m->begin= m->io->position - (m->have - m->used);
 if(readtag(frame, &h, &frames, &delay, &trim)) {
  m->used+= h.fbytes;
  m->begin+= h.fbytes;
  m->lead= 529 + delay;
 }
 if(!frames || !memcmp(frame + 4 + (h.crc ? 2 : 0) + h.sidebytes, "Info", 4)) m->bps= ((h.fbytes - (frame[2] >> 1 & 1)) * 8 * h.hertz / step + 999) / 1000 * 125;
 else m->bps= (u32)((source->size - m->begin) * h.hertz / (frames * step));
 if(!frames) {
  const i64 ms= (i64)((source->size - m->begin) * 1000 / m->bps);
  info->durms= source->wantms > 0 && source->wantms < ms ? source->wantms : ms;
  return pcmlive(&m->pcm, info);
 }
 return pcmopen(&m->pcm, frames * step - trim, info);
}
static void mp3close(void *state) {
 mp3 *m= state;
 free(m->pcm.cache);
}
const demuxops mp3ops= {sizeof(mp3), mp3open, mp3close, pcmseek, pcmnext};
