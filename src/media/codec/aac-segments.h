// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "aac.h"
#include "aac-lc.h"
#include "mp4-audio-index.h"
#include "pcm-packet.h"
typedef struct aac_demuxer_state {
 bool opened;
 const media_input *io;
 mediastatus io_status;
 uint64_t logical_size;
 mp4_audio_index index;
 mp4_audio_index fragment;
 mp4_fragment_config fragment_config;
 uint64_t *segment_ends;
 const uint64_t *segment_offsets;
 size_t segment_count;
 size_t loaded_segment;
 size_t hinted_segment;
 const uint8_t *segment_data;
 size_t segment_size;
 MediaAacLc *decoder;
 pcm_cursor pcm;
 uint64_t next_frame;
 uint64_t cache_start;
 float *cache;
 size_t cache_values;
 size_t cache_capacity;
 uint8_t *input;
 size_t input_capacity;
} aac_demuxer_state;
mediastatus aac_open_segments(aac_demuxer_state *state);
mediastatus aac_open_fragments(aac_demuxer_state *state, const mp4_fragments *fragments);
mediastatus aac_segment_sample(aac_demuxer_state *state, uint64_t frame, const uint8_t **data, size_t *size);
