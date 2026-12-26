// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "demux.h"
typedef struct pcmfeed {
 const struct resamp *resampler;
 uint64_t length, total, position, start;
 uint32_t rate, channels;
 float *cache;
 size_t frames, most;
 mstatus (*jump)(void *state, uint64_t sample);
 mstatus (*more)(void *state, float *out, int64_t *at, size_t *frames);
} pcmfeed;
mstatus pcmopen(pcmfeed *p, uint64_t length, mediainfo *info);
mstatus pcmlive(pcmfeed *p, mediainfo *info);
mstatus pcmseek(void *state, uint64_t sample);
mstatus pcmnext(void *state, pktview *packet);
