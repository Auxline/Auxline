// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "demux.h"
typedef struct pcmfeed {
 const struct resamp *resampler;
 uint64_t length, total, position, start;
 uint32_t rate, channels;
 float *cache;
 size_t cap, frames, most;
 mediastatus (*jump)(void *state, uint64_t sample);
 mediastatus (*more)(void *state, float *out, int64_t *at, size_t *frames);
} pcmfeed;
mediastatus pcmopen(pcmfeed *p, uint64_t length, mediainfo *info);
mediastatus pcmlive(pcmfeed *p, mediainfo *info);
mediastatus pcmseek(void *state, uint64_t sample);
mediastatus pcmnext(void *state, packetview *packet);
