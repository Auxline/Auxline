// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include "../../../audio.h"
typedef struct opusencoder opusencoder;
typedef struct opusdecoder opusdecoder;
enum { opus_internal = -3, opusbad = -4, opus_alloc_fail = -7 };
opusencoder *opus_encoder_create(int bitrate);
void opus_rate(opusencoder *state, int bitrate);
void opus_reset(opusencoder *state);
int opus_encode_float(opusencoder *state, const float *input, uint8_t *output);
opusdecoder *opus_decoder_create(uint8_t channels, uint8_t streams, uint8_t coupled, const uint8_t *mapping, int16_t gain_q8);
void opus_decoder_destroy(opusdecoder *state);
void opus_rewind(opusdecoder *state);
int opus_decode_float(opusdecoder *state, const uint8_t *packet, int size, float *output, int frames);
int opus_packet_samples(const uint8_t *data, int len, unsigned streams);
const char *opus_strerror(int error);
