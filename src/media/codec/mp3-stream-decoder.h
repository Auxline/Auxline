// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "media-io.h"
#include <stddef.h>
#include <stdint.h>
typedef struct mp3_stream_decoder mp3_stream_decoder;
iorc mp3_stream_dec_open(const ioref *io, mp3_stream_decoder **decoder);
iorc mp3_stream_dec_read(mp3_stream_decoder *decoder, float *samples, size_t sample_capacity, size_t *samples_read);
iorc mp3_stream_info(const mp3_stream_decoder *decoder, uint32_t *sample_rate, uint32_t *channels);
