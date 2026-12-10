// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "abi.h"
enum { no_samples = 120, no_bands = 21 };
struct no_channel {
 float old[no_samples];
 float z, energy[no_bands];
};
struct no_state {
 struct no_channel channel[2];
 uint32_t phase;
 int profile;
};
void no_init(void);
int no_stereo_10x2(struct no_state *s, const float *in, uint8_t *p, int target);
struct no_packet {
 int config, channels, frame_samples, frames, payload_offset;
 uint16_t length[48];
};
int no_packet_parse(const uint8_t *packet, int length, struct no_packet *out, int *consumed);
struct no_celt_filter { int pitch, gain, tap; };
struct no_spectrum {
 float e[2][no_bands], e1[2][no_bands], e2[2][no_bands];
 uint32_t seed;
};
struct no_celt {
 struct no_spectrum spectrum;
 float history[2][1024], tail[2][120], last[2];
 struct no_celt_filter filter, previous;
};
