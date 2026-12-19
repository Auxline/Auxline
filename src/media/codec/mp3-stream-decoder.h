// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "mp3-layer3.h"
#include "mp3-input.h"
typedef struct mp3_stream_decoder {
 const media_input *io;
 mp3_layer3 layer3;
 mp3_input input;
 uint8_t first_header[4];
 uint64_t id3_left;
 uint64_t trailing_tag_bytes;
 uint64_t tag_bytes;
 uint64_t junk_bytes;
 uint32_t sample_rate;
 uint32_t channels;
} mp3_stream_decoder;
iorc mp3_stream_dec_read(mp3_stream_decoder *decoder, float *pcm, size_t *frames);
