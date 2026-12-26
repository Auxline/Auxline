// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "media.h"
typedef struct inops {
 mstatus (*read)(void *input, u8 *buffer, uz cap, uz *read);
 const u8 *(*borrow)(void *input, uz *available);
 mstatus (*seek)(void *input, u64 position);
 mstatus (*size)(void *input, u64 *size);
 mstatus (*segments)(void *input, const u64 **ends, uz *count);
 mstatus (*segment)(void *input, uz segment, const u8 **data, uz *size);
 void (*prefetch)(void *input, uz segment);
 void (*destroy)(void *input);
} inops;
struct mediain {
 const inops *ops;
 stopflag *cancel;
 u64 position;
};
mstatus iocheck(const mediain *input);
mstatus ioexact(mediain *input, u8 *buffer, uz count);
static inline mstatus ioseek(mediain *input, u64 position) { return input->ops->seek(input, position); }
typedef struct mediademux mediademux;
typedef struct demuxin {
 mediain *io;
 u64 size;
 i64 wantms;
} demuxin;
typedef enum codecid { codecopus, codecpcm } codecid;
typedef struct mediainfo {
 codecid codec;
 u32 channels;
 i64 durms;
 i16 gain;
} mediainfo;
typedef struct pktview {
 const void *data;
 i64 tssamples;
 u32 frames, opusbytes, trimend;
} pktview;
typedef struct demuxops {
 uz statesize;
 mstatus (*open)(void *state, const demuxin *source, mediainfo *info);
 void (*close)(void *state);
 mstatus (*seek)(void *state, u64 sample);
 mstatus (*next)(void *state, pktview *packet);
} demuxops;
extern const demuxops webmops, mp3ops, aacops;
mstatus demuxopen(mediain *io, i64 wantms, mediademux **out);
void demuxend(mediademux *demuxer);
const mediainfo *demuxinfo(const mediademux *demuxer);
mstatus demuxseek(mediademux *demuxer, u64 sample);
mstatus demuxnext(mediademux *demuxer, pktview *packet);
typedef struct pcmfeed {
 const struct resamp *resampler;
 u64 length, total, position, start;
 u32 rate, channels;
 float *cache;
 uz frames, most;
 mstatus (*jump)(void *state, u64 sample);
 mstatus (*more)(void *state, float *out, i64 *at, uz *frames);
} pcmfeed;
mstatus pcmopen(pcmfeed *p, u64 length, mediainfo *info);
mstatus pcmlive(pcmfeed *p, mediainfo *info);
mstatus pcmseek(void *state, u64 sample);
mstatus pcmnext(void *state, pktview *packet);
