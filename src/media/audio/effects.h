// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media.h"
#include "vec.h"
static constexpr int vibsize = 192, verblines = 4, hop = 1200, overlap = 240;
typedef struct lfo {
 double phase;
 float hz, depth;
} lfo;
typedef struct vibrato {
 f2 ring[vibsize + 3];
 uint32_t at;
 double phase;
 float hz, depth;
 bool on;
} vibrato;
typedef struct lowpass {
 f2 last;
 float smoothing;
 bool warm;
} lowpass;
typedef struct tape {
 float samples[1423 + 1877 + 2237 + 2591];
 size_t at[verblines];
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
 size_t at, ready, keep;
 bool tailed;
} stretcher;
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
void reverberate(float *pcm, reverb *r);
void stretchzero(stretcher *s);
size_t stretchneed(const stretcher *s);
size_t stretchfeed(stretcher *s, const float *in, size_t have, bool last);
size_t stretchpull(stretcher *s, float *to, size_t count);
