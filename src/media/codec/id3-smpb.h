// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "media-io.h"
typedef struct itunes_gapless {
 uint64_t priming;
 uint64_t padding;
 uint64_t content;
} itunes_gapless;
uint32_t id3_tag_size(const uint8_t header[static 10]);
int parse_id3_smpb(const uint8_t *raw, size_t raw_size, itunes_gapless *result);
iorc id3_audio_end(const media_input *view, uint64_t origin, uint64_t stream_size, uint64_t *audio_end);
