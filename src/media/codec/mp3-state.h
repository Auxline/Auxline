// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "mp3-decoder.h"
#include "mp3-layer3.h"
#include "mp3-input.h"
struct MediaMp3Decoder {
 ioref io_view;
 uint64_t io_origin;
 uint64_t stream_size;
 uint64_t audio_end;
 uint64_t audio_start;
 uint8_t first_header[4];
 uint32_t frame_samples;
 unsigned sample_rate;
 unsigned channels;
 uint64_t *frame_index;
 size_t index_count;
 size_t index_capacity;
 uint64_t walked_frames;
 uint64_t walk_offset;
 bool walk_complete;
 uint64_t raw_begin;
 uint64_t source_samples;
 mp3_layer3 layer3;
 mp3_input input;
 uint64_t next_frame;
 float *cache;
 size_t cache_size;
 size_t cache_offset;
 size_t cache_capacity;
 uint64_t cache_start;
 float pcm[(1152UL * 2UL)];
 bool ended;
};
mediastatus mp3_read_at(MediaMp3Decoder *decoder, uint64_t offset, uint8_t *buffer, size_t size, size_t *received);
mediastatus mp3_walk(MediaMp3Decoder *decoder, uint64_t target);
mediastatus mp3_reposition(MediaMp3Decoder *decoder, uint64_t sample);
