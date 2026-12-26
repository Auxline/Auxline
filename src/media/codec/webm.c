// SPDX-License-Identifier: Apache-2.0
#include "opus.h"
#include "bytes.h"
#include "demux.h"
#include "grow.h"
#include <math.h>
#include <string.h>
typedef struct ebml {
 uint32_t id;
 uint64_t start, data, end;
} ebml;
typedef struct cue { uint64_t time, at; } cue;
typedef struct webm {
 mediain *io;
 uint64_t size, segment, first, cluster, time, scale, track;
 int64_t origin, from;
 uint32_t delay;
 mstatus fail;
 bool started;
 cue *cues;
 size_t count, cap, room, near;
 uint8_t *block;
 const uint8_t *view;
 uint64_t base;
} webm;
static const uint8_t *here(webm *d, size_t n) {
 const uint64_t at = d->io->position - d->base;
 if(n <= d->near && at <= d->near - n) return d->view + at;
 d->base = d->io->position;
 d->near = 0;
 d->view = d->io->ops->borrow(d->io, &d->near);
 return n <= d->near ? d->view : nullptr;
}
static void take(webm *d, void *out, size_t n) {
 const uint8_t *from = here(d, n);
 if(from) {
  memcpy(out, from, n);
  d->io->position += n;
 } else if(d->fail == mediaok) {
  d->fail = ioexact(d->io, out, n);
  d->near = 0;
 }
}
static uint64_t vint(webm *d, bool id) {
 uint8_t b = 0;
 take(d, &b, 1);
 const int more = b ? __builtin_clz(b) - 24 : 0;
 const uint64_t mask = (UINT64_C(1) << 7 * (more + 1)) - 1;
 uint64_t value = b;
 for(int i = 0; i < more; ++i) take(d, &b, 1), value = value << 8 | b;
 return id ? value : (value & mask) == mask ? UINT64_MAX : value & mask;
}
static bool element(webm *d, uint64_t end, ebml *e) {
 if(d->fail != mediaok || d->io->position >= end) return false;
 e->start = d->io->position;
 e->id = (uint32_t)vint(d, true);
 const uint64_t size = vint(d, false);
 e->data = d->io->position;
 e->end = size > end - e->data ? end : e->data + size;
 return d->fail == mediaok;
}
static uint64_t number(webm *d, const ebml *e) {
 uint8_t b[8];
 const uint64_t n = e->end - e->data;
 take(d, b, n);
 return readbe(b, n);
}
static double real(webm *d, const ebml *e) {
 const uint64_t bits = number(d, e);
 float narrow;
 double wide;
 memcpy(&narrow, &(uint32_t){(uint32_t)bits}, sizeof(narrow));
 memcpy(&wide, &bits, sizeof(wide));
 return e->end - e->data == 4 ? (double)narrow : wide;
}
static void note(webm *d, uint64_t time, uint64_t at) {
 if(d->count == d->cap) d->cues = growarray(d->cues, &d->cap, d->count + 1, 16, sizeof(*d->cues));
 d->cues[d->count++] = (cue){time, at};
}
static void readtrack(webm *d, uint64_t end, mediainfo *info) {
 uint8_t codec[6] = {}, h[19] = {};
 uint64_t track = 0;
 for(ebml e; element(d, end, &e); d->io->position = e.end)
  if(e.id == 0xd7) track = number(d, &e);
  else if(e.id == 0x86) take(d, codec, sizeof(codec));
  else if(e.id == 0x63a2) take(d, h, sizeof(h));
 if(memcmp(codec, "A_OPUS", sizeof(codec))) return;
 *info = (mediainfo){.codec = codecopus, .channels = h[9], .gain = (int16_t)(h[16] | h[17] << 8)};
 d->delay = (uint32_t)(h[10] | h[11] << 8);
 d->track = track;
}
static mstatus webmnext(void *state, pktview *packet) {
 webm *d = state;
 for(ebml e; element(d, d->size, &e);) {
  const uint64_t after = e.end;
  uint64_t pad = 0;
  uint8_t h[3];
  if(e.id == 0x1f43b675) {
   d->cluster = e.start;
   continue;
  }
  if(e.id == 0xe7) {
   d->time = number(d, &e);
   if(!d->count || d->time > d->cues[d->count - 1].time) note(d, d->time, d->cluster);
  } else if(e.id == 0xa0) {
   for(ebml c; element(d, after, &c); d->io->position = c.end)
    if(c.id == 0xa1) e = c;
    else if(c.id == 0x75a2) pad = number(d, &c);
   d->io->position = e.data;
  }
  if((e.id != 0xa3 && e.id != 0xa1) || vint(d, false) != d->track) {
   d->io->position = after;
   continue;
  }
  take(d, h, sizeof(h));
  const size_t n = e.end - d->io->position;
  const uint8_t *data = here(d, n);
  if(!data) {
   if(n > d->room) {
    free(d->block);
    d->block = malloc(d->room = n);
   }
   take(d, d->block, n);
   data = d->block;
  }
  d->io->position = after;
  if(d->fail != mediaok) break;
  const int frames = opuslen(data, (int)n);
  if(frames <= 0) return badmedia;
  const int64_t at = llrint((double)((int64_t)d->time + (int16_t)readbe16(h)) * (double)d->scale * 48e-6);
  if(!d->started) d->origin = at;
  d->started = true;
  const int64_t sample = at - d->origin - d->delay;
  if(sample + frames <= d->from) continue;
  *packet = (pktview){.data = data, .tssamples = sample, .frames = (uint32_t)frames, .opusbytes = (uint32_t)n, .trimend = (uint32_t)((pad * 48 + 500'000) / 1'000'000)};
  return mediaok;
 }
 return d->fail == mediaok ? mediaeof : d->fail;
}
static mstatus webmseek(void *state, uint64_t sample) {
 webm *d = state;
 const int64_t from = (int64_t)sample - 12000;
 const double want = (double)(from + d->origin + d->delay) / (double)d->scale / 48e-6;
 cue best = {.at = d->first};
 for(size_t i = 0; i < d->count; ++i)
  if((double)d->cues[i].time <= want && d->cues[i].time >= best.time) best = d->cues[i];
 d->from = from;
 d->io->position = best.at;
 return d->fail;
}
static mstatus webmopen(void *state, const demuxin *source, mediainfo *info) {
 webm *d = state;
 double length = 0;
 uint64_t time = 0;
 *d = (webm){.io = source->io, .size = source->size, .scale = 1'000'000, .from = INT64_MIN};
 for(ebml e; !d->first && element(d, d->size, &e); d->io->position = e.end) switch(e.id) {
  case 0x18538067: d->segment = e.data; [[fallthrough]];
  case 0x1549a966:
  case 0x1654ae6b:
  case 0x1c53bb6b:
  case 0xbb:
  case 0xb7: e.end = e.data; break;
  case 0x2ad7b1: d->scale = number(d, &e); break;
  case 0x4489: length = real(d, &e); break;
  case 0xae: readtrack(d, e.end, info); break;
  case 0xb3: time = number(d, &e); break;
  case 0xf1: note(d, time, d->segment + number(d, &e)); break;
  case 0x1f43b675: e.end = d->first = e.start; break;
  }
 if(d->fail != mediaok) return d->fail;
 if(!d->first || !d->track) return nosource;
 pktview packet;
 const mstatus status = webmnext(d, &packet);
 if(status != mediaok) return status;
 const double ms = length * (double)d->scale / 1e6 - (double)d->origin / 48;
 if(ms > 0) info->durms = llrint(ms);
 d->io->position = d->first;
 return d->fail;
}
static void webmclose(void *state) {
 webm *d = state;
 free(d->cues);
 free(d->block);
}
const demuxops webmops = {sizeof(webm), webmopen, webmclose, webmseek, webmnext};
