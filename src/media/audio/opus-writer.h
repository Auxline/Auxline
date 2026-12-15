// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "abi.h"
#include "audio.h"
typedef enum opus_writer_status {
 opus_writer_ok = 0,
 opus_bad_bitrate,
 writer_create_failed,
 writer_inactive,
 writer_bad_pcm,
 writer_encode_failed,
 opus_bad_packet
} opus_writer_status;
opus_writer_status opus_writer_start(OpusEncoder **encoder, int bitrate);
opus_writer_status opus_writer_encode(OpusEncoder *encoder, const float *pcm, unsigned char *output, size_t *written, int *opus_error);
bool writer_set_bitrate(OpusEncoder *encoder, int bitrate);
bool writer_reset(OpusEncoder **encoder);
void opus_writer_stop(OpusEncoder **encoder);
