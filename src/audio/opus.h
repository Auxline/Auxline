// SPDX-License-Identifier: Apache-2.0
#pragma once
typedef struct opustx opustx;
typedef struct opusrx opusrx;
opustx *opusenc(int bitrate);
void opusrate(opustx *state, int bitrate);
void opusreset(opustx *state);
void opuswarm(opustx *state, const float *input);
int encopus(opustx *state, const float *input, u8 *output);
opusrx *opusdec(u8 channels, i16 gainq8);
void opusback(opusrx *state);
void decopus(opusrx *state, const u8 *packet, int size, float *output);
int opuslen(const u8 *data, int len);
void dctrun(const float *in, float *out, int n);
void mdctinit(float *weights);
void nomdct(const float *old, const float *in, float *coeff, int active);
void unmdct(const float *x, float *pcm, float *tail, int n);
