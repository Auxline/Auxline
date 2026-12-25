// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "opus.h"
enum { nosamples = 120, nobands = 21 };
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
int stereopack(struct nostate *s, const float *in, uint8_t *p, int target);
struct nopacket {
 int config, channels, samples, frames, payloadoffset;
 uint16_t length[48];
};
int packetparse(const uint8_t *packet, int length, struct nopacket *out);
struct celtfilter { int pitch, gain, tap; };
struct nospectrum {
 float e[2][nobands], e1[2][nobands], e2[2][nobands];
 uint32_t seed;
};
struct nocelt {
 struct nospectrum spectrum;
 float history[2][1024], tail[2][120], last[2];
 struct celtfilter filter, previous;
};
void wbreset(struct nocelt *s);
void wbdecode48(struct nocelt *s, const uint8_t *packet, const struct nopacket *p, float *output, int channels);
