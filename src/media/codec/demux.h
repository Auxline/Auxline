// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "audio.h"
#include "media-io.h"
#include <stddef.h>
#include <stdint.h>
typedef struct MediaDemuxer MediaDemuxer;
typedef struct demux_source {
 const media_input *io;
 uint64_t origin, size;
 int64_t want_duration_ms;
} demux_source;
typedef enum codec_id { codec_opus = 0, codec_pcm_f32 = 2 } codec_id;
typedef struct mediainfo {
 codec_id codec;
 uint32_t channels;
 int64_t duration_ms;
 int16_t opus_gain_q8;
 uint8_t mapping_family;
 uint8_t opus_streams;
 uint8_t coupled_streams;
 uint8_t opus_mapping[8];
} mediainfo;
typedef struct packet_view {
 const void *data;
 int64_t timestamp_samples;
 uint32_t frames;
 uint32_t opus_bytes;
 uint32_t trim_start;
 uint32_t trim_end;
} packet_view;
mediastatus demux_open(const media_input *io, int64_t want_duration_ms, MediaDemuxer **out);
void media_demuxer_close(MediaDemuxer *demuxer);
const mediainfo *demuxer_get_info(const MediaDemuxer *demuxer);
mediastatus media_demuxer_seek(MediaDemuxer *demuxer, uint64_t sample);
mediastatus media_demuxer_next(MediaDemuxer *demuxer, packet_view *packet);
