// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include "../../../audio.h"
typedef struct OpusEncoder OpusEncoder;
typedef struct OpusDecoder OpusDecoder;
enum { opus_internal = -3, opus_invalid_packet = -4, opus_alloc_fail = -7 };
OpusEncoder *opus_encoder_create(int bitrate);
void opus_rate(OpusEncoder *state, int bitrate);
void opus_reset(OpusEncoder *state);
int opus_encode_float(OpusEncoder *state, const float *input, uint8_t *output);
OpusDecoder *opus_decoder_create(uint8_t channels, uint8_t streams, uint8_t coupled, const uint8_t *mapping, int16_t gain_q8);
void opus_decoder_destroy(OpusDecoder *state);
void opus_rewind(OpusDecoder *state);
int opus_decode_float(OpusDecoder *state, const uint8_t *packet, int size, float *output, int frames);
int opus_packet_samples(const uint8_t *data, int len, unsigned streams);
const char *opus_strerror(int error);
