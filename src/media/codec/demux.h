// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "media.h"
typedef struct inops {
 mstatus (*read)(void *input, uint8_t *buffer, size_t cap, size_t *read);
 const uint8_t *(*borrow)(void *input, size_t *available);
 mstatus (*seek)(void *input, uint64_t position);
 mstatus (*size)(void *input, uint64_t *size);
 mstatus (*segments)(void *input, const uint64_t **ends, size_t *count);
 mstatus (*segment)(void *input, size_t segment, const uint8_t **data, size_t *size);
 void (*prefetch)(void *input, size_t segment);
 void (*destroy)(void *input);
} inops;
struct mediain {
 const inops *ops;
 stopflag *cancel;
 uint64_t position;
};
mstatus iocheck(const mediain *input);
mstatus ioexact(mediain *input, uint8_t *buffer, size_t count);
static inline mstatus ioseek(mediain *input, uint64_t position) { return input->ops->seek(input, position); }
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
