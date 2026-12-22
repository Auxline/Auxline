// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media-io.h"
#include <stddef.h>
#include <stdint.h>
typedef struct [[gnu::packed]] mp4_sample {
 uint64_t offset;
 uint32_t size;
} mp4_sample;
typedef struct mp4_index {
 mp4_sample *samples;
 size_t sample_count;
 size_t sample_capacity;
 uint8_t config[64];
 size_t config_size;
 uint32_t sample_rate;
 uint32_t channels;
 uint64_t start;
 uint64_t length;
} mp4_index;
typedef struct mp4_track {
 uint32_t track_id;
 uint32_t default_duration;
 uint32_t default_size;
} mp4_track;
typedef struct mp4_fragments {
 uint64_t *ends;
 uint64_t *offsets;
 size_t count;
 mp4_track config;
} mp4_fragments;
mediastatus mp4_index_read(const media_input *io, uint64_t file_size, mp4_index *index, mp4_fragments *fragments);
mediastatus mp4_fragment_init(const uint8_t *data, size_t size, mp4_index *index, mp4_track *config);
mediastatus mp4_fragment_index(const uint8_t *data, size_t size, const mp4_track *config, uint64_t expected_start, uint64_t expected_length, mp4_index *index);
void mp4_index_clear(mp4_index *index);
