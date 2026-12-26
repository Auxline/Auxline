// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include "../../../audio.h"
typedef struct opustx opustx;
typedef struct opusrx opusrx;
opustx *opusenc(int bitrate);
void opusrate(opustx *state, int bitrate);
void opusreset(opustx *state);
void opuswarm(opustx *state, const float *input);
int encopus(opustx *state, const float *input, uint8_t *output);
opusrx *opusdec(uint8_t channels, int16_t gainq8);
void opusback(opusrx *state);
void decopus(opusrx *state, const uint8_t *packet, int size, float *output);
int opuslen(const uint8_t *data, int len);
