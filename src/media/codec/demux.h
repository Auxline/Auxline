// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "input.h"
typedef struct mediademux mediademux;
typedef struct demuxin {
 mediain *io;
 uint64_t size;
 int64_t want_ms;
} demuxin;
typedef enum codecid { codecopus, codecpcm } codecid;
typedef struct mediainfo {
 codecid codec;
 uint32_t channels;
 int64_t duration_ms;
 int16_t gain;
 uint8_t family, streams, coupled, mapping[8];
} mediainfo;
typedef struct packetview {
 const void *data;
 int64_t tssamples;
 uint32_t frames, opusbytes, trimend;
} packetview;
typedef struct demuxops {
 size_t statesize;
 mediastatus (*open)(void *state, const demuxin *source, mediainfo *info);
 void (*close)(void *state);
 mediastatus (*seek)(void *state, uint64_t sample);
 mediastatus (*next)(void *state, packetview *packet);
} demuxops;
extern const demuxops webmops, mp3ops, aacops;
mediastatus demuxopen(mediain *io, int64_t want_ms, mediademux **out);
void demuxclose(mediademux *demuxer);
const mediainfo *demuxinfo(const mediademux *demuxer);
mediastatus demuxseek(mediademux *demuxer, uint64_t sample);
mediastatus demuxnext(mediademux *demuxer, packetview *packet);
