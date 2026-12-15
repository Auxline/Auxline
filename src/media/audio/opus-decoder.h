// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../codec/demux.h"
#include "abi.h"
#include <stddef.h>
#include <stdint.h>
typedef enum opus_decoder_status : uint8_t {
 opus_decoder_ok = 0,
 opus_dec_badarg,
 opus_decode_nomem,
 opus_bad_mapping,
 opus_dec_failed,
 opus_packet_oversize,
 opus_out_limit,
 opus_frame_limit,
 opus_decode_failed
} opus_decoder_status;
typedef struct opus_reader {
 union {
  OpusDecoder *single;
  OpusMSDecoder *multi;
 };
 unsigned channels;
 bool multistream;
} opus_reader;
opus_decoder_status opus_decoder_create(const mediainfo *info, opus_reader *decoder, int *opus_error);
opus_decoder_status opus_decoder_reset(opus_reader *decoder, int16_t gain_q8, int *opus_error);
opus_decoder_status opus_dec_float(opus_reader *decoder, const uint8_t *packet, size_t packet_size, float *output, size_t out_sample_cap, int frame_capacity, int *frames,
                                   int *opus_error);
void opus_decoder_clear(opus_reader *decoder);
