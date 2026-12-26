// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "input.h"
typedef struct mediademux mediademux;
typedef struct demuxin {
 mediain *io;
 uint64_t size;
 int64_t wantms;
} demuxin;
typedef enum codecid { codecopus, codecpcm } codecid;
typedef struct mediainfo {
 codecid codec;
 uint32_t channels;
 int64_t durms;
 int16_t gain;
} mediainfo;
typedef struct pktview {
 const void *data;
 int64_t tssamples;
 uint32_t frames, opusbytes, trimend;
} pktview;
typedef struct demuxops {
 size_t statesize;
 mstatus (*open)(void *state, const demuxin *source, mediainfo *info);
 void (*close)(void *state);
 mstatus (*seek)(void *state, uint64_t sample);
 mstatus (*next)(void *state, pktview *packet);
} demuxops;
extern const demuxops webmops, mp3ops, aacops;
mstatus demuxopen(mediain *io, int64_t wantms, mediademux **out);
void demuxend(mediademux *demuxer);
const mediainfo *demuxinfo(const mediademux *demuxer);
mstatus demuxseek(mediademux *demuxer, uint64_t sample);
mstatus demuxnext(mediademux *demuxer, pktview *packet);
