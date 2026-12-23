// SPDX-License-Identifier: Apache-2.0
#include "../audio/resampler.h"
#include "grow.h"
#include "feed.h"
#include <string.h>
static thread_local float buf[mixsamples];
static void setlength(pcmfeed *p, uint64_t length) {
 p->length = length;
 p->total = (length * pcmrate + p->rate - 1) / p->rate;
}
static mediastatus start(pcmfeed *p, mediainfo *info) {
 info->codec = codecpcm;
 info->channels = p->channels;
 if(p->rate == pcmrate) return mediaok;
 p->resampler = resamplerat(p->rate);
 return p->resampler ? mediaok : nomemory;
}
mediastatus pcmopen(pcmfeed *p, uint64_t length, mediainfo *info) {
 setlength(p, length);
 info->duration_ms = (int64_t)(length * 1000 / p->rate);
 return start(p, info);
}
mediastatus pcmlive(pcmfeed *p, mediainfo *info) {
 p->length = p->total = INT64_MAX;
 return start(p, info);
}
mediastatus pcmseek(void *state, uint64_t sample) {
 pcmfeed *p = state;
 p->position = sample < p->total ? sample : p->total;
 return mediaok;
}
static mediastatus feed(pcmfeed *p, uint64_t first) {
 const uint64_t played = first - p->start < p->frames ? first - p->start : p->frames;
 p->start += played;
 p->frames -= played;
 if(played) memmove(p->cache, p->cache + played * p->channels, p->frames * p->channels * sizeof(float));
 const size_t used = p->frames * p->channels, needed = used + p->most;
 if(needed > p->cap) {
  float *cache = growarray(p->cache, &p->cap, needed, 1024, sizeof(float));
  if(!cache) return nomemory;
  p->cache = cache;
 }
 float *out = p->cache + used;
 const int64_t from = (int64_t)(p->start + p->frames);
 int64_t at;
 size_t n;
 const mediastatus status = p->more(p, out, &at, &n);
 if(status != mediaok) return status;
 const int64_t end = at + (int64_t)n, to = end < (int64_t)p->length ? end : (int64_t)p->length;
 if(to <= from) return mediaok;
 if(from > at) memmove(out, out + (size_t)(from - at) * p->channels, (size_t)(to - from) * p->channels * sizeof(float));
 p->frames += (size_t)(to - from);
 return mediaok;
}
mediastatus pcmnext(void *state, packetview *packet) {
 pcmfeed *p = state;
 while(p->position < p->total) {
  const uint64_t left = p->total - p->position;
  const unsigned count = left < framesamples ? (unsigned)left : framesamples;
  uint64_t first = p->position * p->rate / pcmrate, last = (p->position + count - 1) * p->rate / pcmrate;
  if(p->resampler) {
   first -= first < radius - 1 ? first : radius - 1;
   last += radius;
  }
  if(last >= p->length) last = p->length - 1;
  mediastatus status = mediaok;
  if(first < p->start || first > p->start + p->frames) {
   status = p->jump(p, first);
   p->start = first;
   p->frames = 0;
  }
  while(status == mediaok && p->start + p->frames <= last) status = feed(p, first);
  if(status == mediaeof) {
   setlength(p, p->start + p->frames);
   continue;
  }
  if(status != mediaok) return status;
  const float *data = p->cache + (first - p->start) * p->channels;
  if(p->resampler) {
   resample(p->resampler, data, first, p->length, p->channels, p->position, count, buf);
   data = buf;
  }
  *packet = (packetview){.data = data, .tssamples = (int64_t)p->position, .frames = count};
  p->position += count;
  return mediaok;
 }
 return mediaeof;
}
