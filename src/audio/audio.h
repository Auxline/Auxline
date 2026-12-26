// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "media.h"
typedef float f2 simd(8);
typedef float f4 simd(16);
typedef float f8 simd(32);
static inline f8 load8(const void *p) {
 f8 v;
 __builtin_memcpy_inline(&v, p, sizeof v);
 return v;
}
static inline void store8(void *p, f8 v) { __builtin_memcpy_inline(p, &v, sizeof v); }
static inline float sum8(f8 v) {
 const f4 four= shuf(v, v, 0, 1, 2, 3) + shuf(v, v, 4, 5, 6, 7), two= four + shuf(four, four, 2, 3, -1, -1);
 return two[0] + two[1];
}
static inline void turn4(f8 *v) {
 const f8 a= shuf(v[0], v[1], 0, 8, 1, 9, 4, 12, 5, 13), b= shuf(v[0], v[1], 2, 10, 3, 11, 6, 14, 7, 15);
 const f8 c= shuf(v[2], v[3], 0, 8, 1, 9, 4, 12, 5, 13), d= shuf(v[2], v[3], 2, 10, 3, 11, 6, 14, 7, 15);
 v[0]= shuf(a, c, 0, 1, 8, 9, 4, 5, 12, 13);
 v[1]= shuf(a, c, 2, 3, 10, 11, 6, 7, 14, 15);
 v[2]= shuf(b, d, 0, 1, 8, 9, 4, 5, 12, 13);
 v[3]= shuf(b, d, 2, 3, 10, 11, 6, 7, 14, 15);
}
static inline void turn2(f8 *v) {
 const f8 a= shuf(v[0], v[1], 0, 1, 8, 9, 4, 5, 12, 13), b= shuf(v[0], v[1], 2, 3, 10, 11, 6, 7, 14, 15);
 const f8 c= shuf(v[2], v[3], 0, 1, 8, 9, 4, 5, 12, 13), d= shuf(v[2], v[3], 2, 3, 10, 11, 6, 7, 14, 15);
 v[0]= shuf(a, c, 0, 1, 2, 3, 8, 9, 10, 11);
 v[1]= shuf(b, d, 0, 1, 2, 3, 8, 9, 10, 11);
 v[2]= shuf(a, c, 4, 5, 6, 7, 12, 13, 14, 15);
 v[3]= shuf(b, d, 4, 5, 6, 7, 12, 13, 14, 15);
}
static constexpr int vibsize= 192, verblines= 4, hop= 1200, overlap= 240;
typedef struct lfo {
 double phase;
 float hz, depth;
} lfo;
typedef struct vibrato {
 f2 ring[vibsize + 3];
 u32 at;
 double phase;
 float hz, depth;
} vibrato;
typedef struct lowpass {
 f2 last;
 float smoothing;
 bool warm;
} lowpass;
typedef struct tape {
 float samples[1423 + 1877 + 2237 + 2591];
 uz at[verblines];
 f4 filtered;
} tape;
typedef struct reverb {
 tape *tape;
 f4 feedback;
 float mix, damping;
} reverb;
typedef struct equalizer {
 float gains[32], in[2][2], out[2][32];
 bool on;
} equalizer;
typedef struct stretcher {
 float out[(hop + 16) * 2], tail[overlap * 2];
 double step, tempo, phase, skip;
 uz at, ready, keep;
 bool tailed;
} stretcher;
static inline int min(int a, int b) { return a < b ? a : b; }
static inline int max(int a, int b) { return a > b ? a : b; }
static inline float clamp1(float x) { return x > -1 ? x < 1 ? x : 1 : -1; }
void rotate(float *pcm, lfo *l);
void tremolo(float *pcm, lfo *l);
void distort(float *pcm, const fxdistort *d);
void vibrate(float *pcm, vibrato *v);
void smooth(float *pcm, lowpass *l);
void mix(float *pcm, const stereomix *m);
void eqset(equalizer *e, const float gains[eqbands]);
void eqreset(equalizer *e);
void equalize(float *pcm, equalizer *e);
void reverbset(reverb *r, const fxreverb *to);
void reverbrun(float *pcm, reverb *r);
void stzero(stretcher *s);
uz stneed(const stretcher *s);
uz stfeed(stretcher *s, const float *in, uz have, bool last);
uz stpull(stretcher *s, float *to, uz count);
