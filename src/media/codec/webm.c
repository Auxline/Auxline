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
 uint64_t size, segment, first, cuesat, cluster, time, scale, track;
 int64_t origin, from;
 uint32_t delay, streams;
 mediastatus fail;
 bool started, looked;
 cue *cues;
 size_t count, cap, room;
 uint8_t *block;
} webm;
static void take(webm *d, void *out, size_t n) {
 if(d->fail == mediaok) d->fail = ioexact(d->io, out, n);
 if(d->fail != mediaok) memset(out, 0, n);
}
static void jump(webm *d, uint64_t at) {
 if(d->fail == mediaok) d->fail = at > d->size ? badmedia : ioseek(d->io, at);
}
static uint64_t vint(webm *d, bool id) {
 uint8_t b[8];
 take(d, b, 1);
 if(!*b && d->fail == mediaok) d->fail = badmedia;
 const unsigned more = *b ? (unsigned)__builtin_clz(*b) - 24 : 0;
 take(d, b + 1, more);
 const uint64_t value = readbe(b, more + 1), mask = (UINT64_C(1) << 7 * (more + 1)) - 1;
 return id ? value : (value & mask) == mask ? UINT64_MAX : value & mask;
}
static bool element(webm *d, uint64_t end, ebml *e) {
 if(d->fail != mediaok || d->io->position >= end) return false;
 e->start = d->io->position;
 e->id = (uint32_t)vint(d, true);
 const uint64_t size = vint(d, false);
 e->data = d->io->position;
 if(e->data > end) d->fail = badmedia;
 e->end = size > end - e->data ? end : e->data + size;
 return d->fail == mediaok;
}
static uint64_t number(webm *d, const ebml *e) {
 uint8_t b[8];
 const uint64_t n = e->end - e->data;
 if(n > sizeof(b)) {
  d->fail = badmedia;
  return 0;
 }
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
 if(d->count == d->cap) {
  cue *cues = growarray(d->cues, &d->cap, d->count + 1, 16, sizeof(*cues));
  if(!cues) {
   d->fail = nomemory;
   return;
  }
  d->cues = cues;
 }
 d->cues[d->count++] = (cue){time, at};
}
static bool opushead(webm *d, const uint8_t *h, size_t n, mediainfo *info) {
 const uint8_t channels = h[9], family = h[18], streams = h[19], coupled = h[20];
 if(n < 19 || !channels || channels > (family ? 8 : 2) || family > 1) return false;
 *info = (mediainfo){.codec = codecopus, .channels = channels, .family = family, .gain = (int16_t)(h[16] | h[17] << 8)};
 if(family) {
  if(n < 21U + channels || !streams || coupled > streams || streams + coupled > channels) return false;
  for(size_t i = 0; i < channels; ++i)
   if(h[21 + i] != 255 && h[21 + i] >= streams + coupled) return false;
  info->streams = streams;
  info->coupled = coupled;
  memcpy(info->mapping, h + 21, channels);
 }
 d->streams = info->streams;
 d->delay = (uint32_t)(h[10] | h[11] << 8);
 return true;
}
static void readtrack(webm *d, uint64_t end, mediainfo *info) {
 uint8_t codec[6] = {}, head[32] = {};
 uint64_t track = 0;
 size_t n = 0;
 for(ebml e; element(d, end, &e); jump(d, e.end)) {
  const uint64_t size = e.end - e.data;
  if(e.id == 0xd7) track = number(d, &e);
  else if(e.id == 0x86) take(d, codec, size < sizeof(codec) ? size : sizeof(codec));
  else if(e.id == 0x63a2) take(d, head, n = size < sizeof(head) ? size : sizeof(head));
 }
 if(!d->track && !memcmp(codec, "A_OPUS", sizeof(codec)) && opushead(d, head, n, info)) d->track = track;
}
static mediastatus webmnext(void *state, packetview *packet) {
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
   if(d->time >> 40) return badmedia;
   if(!d->cuesat && (!d->count || d->time > d->cues[d->count - 1].time)) note(d, d->time, d->cluster);
  } else if(e.id == 0xa0) {
   for(ebml c; element(d, after, &c); jump(d, c.end)) {
    if(c.id == 0xa1) e = c;
    else if(c.id == 0x75a2) pad = number(d, &c);
   }
   jump(d, e.data);
  }
  if((e.id != 0xa3 && e.id != 0xa1) || vint(d, false) != d->track) {
   jump(d, after);
   continue;
  }
  take(d, h, sizeof(h));
  if(d->fail != mediaok || d->io->position >= e.end) break;
  const size_t n = e.end - d->io->position;
  if(h[2] & 6 || n > 65536) return nosource;
  size_t left = 0;
  const uint8_t *data = d->io->ops->borrow(d->io, &left);
  if(!data || left < n) {
   if(n > d->room) {
    free(d->block);
    d->block = malloc(n);
    d->room = d->block ? n : 0;
   }
   if(!d->room) return nomemory;
   take(d, d->block, n);
   data = d->block;
  }
  jump(d, after);
  if(d->fail != mediaok) break;
  const int frames = opussamples(data, (int)n, d->streams);
  if(frames <= 0) return badmedia;
  const int64_t at = llrint((double)((int64_t)d->time + (int16_t)readbe16(h)) * (double)d->scale * 48e-6);
  if(!d->started) d->origin = at;
  d->started = true;
  const int64_t sample = at - d->origin - d->delay;
  if(sample + frames <= d->from) continue;
  const uint64_t trim = pad >> 40 ? 0 : (pad * 48 + 500'000) / 1'000'000;
  *packet =
  (packetview){.data = data, .tssamples = sample, .frames = (uint32_t)frames, .opusbytes = (uint32_t)n, .trimend = trim < (uint64_t)frames ? (uint32_t)trim : (uint32_t)frames};
  return mediaok;
 }
 return d->fail == mediaok ? mediaeof : d->fail;
}
static void loadcues(webm *d) {
 ebml e;
 d->looked = true;
 if(!d->cuesat) return;
 jump(d, d->cuesat);
 if(!element(d, d->size, &e) || e.id != 0x1c53bb6b) return;
 const uint64_t end = e.end;
 for(uint64_t time = 0; element(d, end, &e);) {
  if(e.id == 0xbb || e.id == 0xb7) continue;
  if(e.id == 0xb3) time = number(d, &e);
  else if(e.id == 0xf1) note(d, time, d->segment + number(d, &e));
  jump(d, e.end);
 }
}
static mediastatus webmseek(void *state, uint64_t sample) {
 webm *d = state;
 const int64_t from = (int64_t)sample - 12000;
 if(from > 0 && !d->looked) loadcues(d);
 const double want = (double)(from + d->origin + d->delay) / (double)d->scale / 48e-6;
 cue best = {.at = d->first};
 for(size_t i = 0; i < d->count; ++i)
  if((double)d->cues[i].time <= want && d->cues[i].time >= best.time) best = d->cues[i];
 d->from = from;
 jump(d, best.at);
 return d->fail;
}
static mediastatus webmopen(void *state, const demuxin *source, mediainfo *info) {
 webm *d = state;
 double length = 0;
 uint64_t target = 0;
 *d = (webm){.io = source->io, .size = source->size, .scale = 1'000'000, .from = INT64_MIN};
 for(ebml e; !d->first && element(d, d->size, &e); jump(d, e.end)) switch(e.id) {
  case 0x18538067: d->segment = e.data; [[fallthrough]];
  case 0x1549a966:
  case 0x1654ae6b:
  case 0x114d9b74:
  case 0x4dbb: e.end = e.data; break;
  case 0x2ad7b1: d->scale = number(d, &e); break;
  case 0x4489: length = real(d, &e); break;
  case 0xae: readtrack(d, e.end, info); break;
  case 0x53ab: target = number(d, &e); break;
  case 0x53ac:
   if(target == 0x1c53bb6b) d->cuesat = d->segment + number(d, &e);
   break;
  case 0x1c53bb6b: d->cuesat = e.start; break;
  case 0x1f43b675: e.end = d->first = e.start; break;
  }
 if(d->fail != mediaok) return d->fail;
 if(!d->first || !d->track || !d->scale || d->scale > 1'000'000'000) return nosource;
 packetview packet;
 const mediastatus status = webmnext(d, &packet);
 if(status != mediaok) return status == mediaeof ? badmedia : status;
 const double ms = length * (double)d->scale / 1e6 - (double)d->origin / 48;
 if(ms > 0 && ms < 1e10) info->duration_ms = llrint(ms);
 jump(d, d->first);
 return d->fail;
}
static void webmclose(void *state) {
 webm *d = state;
 free(d->cues);
 free(d->block);
}
const demuxops webmops = {sizeof(webm), webmopen, webmclose, webmseek, webmnext};
