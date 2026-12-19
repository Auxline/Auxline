// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "demux.h"
typedef struct demuxer_ops {
 size_t state_size;
 bool needs_known_size;
 mediastatus (*probe)(const demux_source *source, bool *matches);
 mediastatus (*open)(const demux_source *source, void *state, mediainfo *info);
 void (*close)(void *state);
 mediastatus (*seek)(void *state, uint64_t sample);
 mediastatus (*next)(void *state, packet_view *packet);
} demuxer_ops;
extern const demuxer_ops webm_demuxer_ops;
extern const demuxer_ops mp3_demuxer_ops;
extern const demuxer_ops mp3_stream_ops;
