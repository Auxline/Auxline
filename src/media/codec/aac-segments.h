// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "aac.h"
#include "aac-lc.h"
#include "mp4-audio-index.h"
#include "pcm-packet.h"
#include "speaker-layout.h"
enum { aac_max_unit = 65536, aac_max_adts = 262'144 };
typedef struct adtshdr { unsigned profile, frequency, channels, header, length; } adtshdr;
static inline bool adts_sync(const uint8_t *bytes) { return bytes[0] == 0xff && (bytes[1] & 0xf6U) == 0xf0; }
static inline adtshdr adts_fields(const uint8_t *bytes) {
 return (adtshdr){.profile = (bytes[2] >> 6U) + 1U,
                  .frequency = (bytes[2] >> 2U) & 15U,
                  .channels = ((bytes[2] & 1U) << 2U) | (bytes[3] >> 6U),
                  .header = bytes[1] & 1U ? 7 : 9,
                  .length = ((bytes[3] & 3U) << 11U) | ((unsigned)bytes[4] << 3U) | (bytes[5] >> 5U)};
}
typedef struct aac_demuxer_state {
 bool opened;
 ioref io;
 mediastatus io_status;
 uint64_t logical_size;
 mp4_audio_index index;
 mp4_audio_index fragment;
 mp4_fragment_config fragment_config;
 uint64_t *segment_ends;
 size_t segment_count;
 size_t loaded_segment;
 size_t hinted_segment;
 const uint8_t *segment_data;
 size_t segment_size;
 bool adts_transport;
 MediaAacLc *decoder;
 pcm_cursor pcm;
 speaker_layout layout;
 uint32_t channel_mask;
 uint64_t next_frame;
 uint64_t decode_pos;
 bool has_cache_start;
 uint64_t cache_start;
 float *cache;
 size_t cache_values;
 size_t cache_capacity;
 uint8_t *input;
 size_t input_capacity;
} aac_demuxer_state;
mediastatus aac_decoder_decode(aac_demuxer_state *state, const uint8_t *input, size_t input_size, int16_t *pcm, const aac_lc_config **format);
mediastatus aac_open_segments(aac_demuxer_state *state);
mediastatus aac_segment_sample(aac_demuxer_state *state, uint64_t frame, const uint8_t **data, size_t *size);
