// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "opus.h"
enum { nosamples= 120, nobands= 21, nooverlap= 120 };
struct nochannel {
 float old[nosamples];
 float z, energy[nobands];
};
struct nostate {
 struct nochannel channel[2];
 uint32_t phase;
 int profile;
};
void noinit(void);
int packduo(struct nostate *s, const float *in, uint8_t *p, int target);
struct nopacket {
 int config, channels, samples, frames, bodyoff;
 uint16_t length[48];
};
int pktparse(const uint8_t *packet, int length, struct nopacket *out);
struct celtflt { int pitch, gain, tap; };
struct nospec {
 float e[2][nobands], e1[2][nobands], e2[2][nobands];
 uint32_t seed;
};
struct nocelt {
 struct nospec spectrum;
 float history[2][1024], tail[2][120], last[2];
 struct celtflt filter, previous;
};
void wbreset(struct nocelt *s);
void wbdec48(struct nocelt *s, const uint8_t *packet, const struct nopacket *p, float *output, int channels);
void dctrun(const float *in, float *out, int n);
void mdctinit(float *weights);
void nomdct(const float *old, const float *in, float *coeff, int active);
void unmdct(const float *x, float *pcm, float *tail, int n);
