// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include "../../../audio.h"
typedef struct opusencoder opusencoder;
typedef struct opusdecoder opusdecoder;
opusencoder *opusenc(int bitrate);
void opusrate(opusencoder *state, int bitrate);
void opusreset(opusencoder *state);
int opusencode(opusencoder *state, const float *input, uint8_t *output);
opusdecoder *opusdec(uint8_t channels, uint8_t streams, uint8_t coupled, const uint8_t *mapping, int16_t gainq8);
void opusdecfree(opusdecoder *state);
void opusrewind(opusdecoder *state);
int opusdecode(opusdecoder *state, const uint8_t *packet, int size, float *output, int frames);
int opussamples(const uint8_t *data, int len, unsigned streams);
