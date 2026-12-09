// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "demux.h"
typedef struct MediaMp3Decoder MediaMp3Decoder;
mediastatus mp3_open_view(const ioref *io, int64_t want_duration_ms, MediaMp3Decoder **decoder, pcm_info *info);
mediastatus mp3_decoder_ensure(MediaMp3Decoder *decoder, uint64_t first_sample, uint64_t last_sample, const float **samples);
void mp3_decoder_close(MediaMp3Decoder *decoder);
