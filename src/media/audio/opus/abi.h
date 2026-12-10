// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include "../../../audio.h"
typedef int32_t opus_int32;
typedef struct OpusEncoder OpusEncoder;
typedef struct OpusDecoder OpusDecoder;
typedef struct OpusMSDecoder OpusMSDecoder;
enum { opus_ok = 0, opus_bad_arg = -1, opus_buf_small = -2, opus_internal = -3, opus_invalid_packet = -4, opus_unimplemented = -5, opus_alloc_fail = -7 };
OpusEncoder *opus_encoder_create(int bitrate);
void opus_rate(OpusEncoder *state, int bitrate);
void opus_reset(OpusEncoder *state);
int opus_encode_float(OpusEncoder *state, const float *input, int samples, unsigned char *output, opus_int32 capacity);
OpusDecoder *opus_decoder_new(opus_int32 rate, int channels, int *error);
void opus_decoder_destroy(OpusDecoder *state);
void opus_rewind(OpusDecoder *state, int gain);
int opus_decode_float(OpusDecoder *state, const unsigned char *packet, opus_int32 size, float *output, int capacity);
OpusMSDecoder *opus_ms_create(opus_int32 rate, int channels, int streams, int coupled, const unsigned char *mapping, int *error);
void opus_ms_free(OpusMSDecoder *state);
void opus_ms_rewind(OpusMSDecoder *state, int gain);
int opus_ms_decode(OpusMSDecoder *state, const unsigned char *packet, opus_int32 size, float *output, int capacity);
int opus_packet_samples(const unsigned char *packet, opus_int32 size);
int opus_ms_packet_samples(const unsigned char *data, opus_int32 len, int streams);
const char *opus_strerror(int error);
