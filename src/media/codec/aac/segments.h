// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "aac.h"
#include "lc.h"
#include "mp4.h"
#include "../pcm-packet.h"
typedef struct aacdemux {
 bool opened;
 const media_input *io;
 mediastatus io_status;
 uint64_t logical_size;
 mp4_index index;
 mp4_index fragment;
 mp4_track fragment_config;
 uint64_t *segment_ends;
 const uint64_t *segment_offsets;
 size_t segment_count;
 size_t loaded_segment;
 size_t hinted_segment;
 const uint8_t *segment_data;
 size_t segment_size;
 aacdecoder *decoder;
 pcm_cursor pcm;
 uint64_t next_frame;
 uint64_t cache_start;
 float *cache;
 size_t cache_values;
 size_t cache_capacity;
 uint8_t *input;
 size_t input_capacity;
} aacdemux;
mediastatus aac_open_segments(aacdemux *state);
mediastatus aac_open_fragments(aacdemux *state, const mp4_fragments *fragments);
mediastatus aac_segment_sample(aacdemux *state, uint64_t frame, const uint8_t **data, mp4_sample *entry);
mediastatus aac_grow_input(aacdemux *state, size_t needed);
