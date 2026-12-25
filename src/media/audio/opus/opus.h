// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include "../../../audio.h"
typedef struct opusencoder opusencoder;
typedef struct opusdecoder opusdecoder;
opusencoder *opusenc(int bitrate);
void opusrate(opusencoder *state, int bitrate);
void opusreset(opusencoder *state);
void opuswarm(opusencoder *state, const float *input);
int opusencode(opusencoder *state, const float *input, uint8_t *output);
opusdecoder *opusdec(uint8_t channels, int16_t gainq8);
void opusrewind(opusdecoder *state);
void opusdecode(opusdecoder *state, const uint8_t *packet, int size, float *output);
int opussamples(const uint8_t *data, int len);
