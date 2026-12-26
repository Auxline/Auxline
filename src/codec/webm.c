// SPDX-License-Identifier: Apache-2.0
#include "audio/opus.h"
#include "codec/codec.h"
typedef struct ebml {
 u32 id;
 u64 start, data, end;
} ebml;
typedef struct cue { u64 time, at; } cue;
typedef struct webm {
 mediain *io;
 u64 size, segment, first, cluster, time, scale, track;
 i64 origin, from;
 u32 delay;
 mstatus fail;
 bool started;
 cue *cues;
 uz count, cap, room, near;
 u8 *block;
 const u8 *view;
 u64 base;
} webm;
static const u8 *here(webm *d, uz n) {
 const u64 at= d->io->position - d->base;
 if(n <= d->near && at <= d->near - n) return d->view + at;
 d->base= d->io->position;
 d->near= 0;
 d->view= d->io->ops->borrow(d->io, &d->near);
 return n <= d->near ? d->view : nullptr;
}
static void take(webm *d, void *out, uz n) {
 const u8 *from= here(d, n);
 if(from) {
  memcpy(out, from, n);
  d->io->position+= n;
 } else if(d->fail == mediaok) {
  d->fail= ioexact(d->io, out, n);
  d->near= 0;
 }
}
static u64 vint(webm *d, bool id) {
 u8 b= 0;
 take(d, &b, 1);
 const int more= b ? clz(b) - 24 : 0;
 const u64 mask= (1UL << 7 * (more + 1)) - 1;
 u64 value= b;
 for(int i= 0; i < more; ++i) take(d, &b, 1), value= value << 8 | b;
 return id ? value : (value & mask) == mask ? u64max : value & mask;
}
static bool element(webm *d, u64 end, ebml *e) {
 if(d->fail != mediaok || d->io->position >= end) return false;
 e->start= d->io->position;
 e->id= (u32)vint(d, true);
 const u64 size= vint(d, false);
 e->data= d->io->position;
 e->end= size > end - e->data ? end : e->data + size;
 return d->fail == mediaok;
}
static u64 number(webm *d, const ebml *e) {
 u8 b[8];
 const u64 n= e->end - e->data;
 take(d, b, n);
 return readbe(b, n);
}
static double real(webm *d, const ebml *e) {
 const u64 bits= number(d, e);
 float narrow;
 double wide;
 memcpy(&narrow, &(u32){(u32)bits}, sizeof(narrow));
 memcpy(&wide, &bits, sizeof(wide));
 return e->end - e->data == 4 ? (double)narrow : wide;
}
static void note(webm *d, u64 time, u64 at) {
 if(d->count == d->cap) d->cues= growarray(d->cues, &d->cap, d->count + 1, 16, sizeof(*d->cues));
 d->cues[d->count++]= (cue){time, at};
}
static void readtrack(webm *d, u64 end, mediainfo *info) {
 u8 codec[6]= {}, h[19]= {};
 u64 track= 0;
 for(ebml e; element(d, end, &e); d->io->position= e.end)
  if(e.id == 0xd7) track= number(d, &e);
  else if(e.id == 0x86) take(d, codec, sizeof(codec));
  else if(e.id == 0x63a2) take(d, h, sizeof(h));
 if(memcmp(codec, "A_OPUS", sizeof(codec))) return;
 *info= (mediainfo){.codec= codecopus, .channels= h[9], .gain= (i16)(h[16] | h[17] << 8)};
 d->delay= (u32)(h[10] | h[11] << 8);
 d->track= track;
}
static mstatus webmnext(void *state, pktview *packet) {
 webm *d= state;
 for(ebml e; element(d, d->size, &e);) {
  const u64 after= e.end;
  u64 pad= 0;
  u8 h[3];
  if(e.id == 0x1f43b675) {
   d->cluster= e.start;
   continue;
  }
  if(e.id == 0xe7) {
   d->time= number(d, &e);
   if(!d->count || d->time > d->cues[d->count - 1].time) note(d, d->time, d->cluster);
  } else if(e.id == 0xa0) {
   for(ebml c; element(d, after, &c); d->io->position= c.end)
    if(c.id == 0xa1) e= c;
    else if(c.id == 0x75a2) pad= number(d, &c);
   d->io->position= e.data;
  }
  if((e.id != 0xa3 && e.id != 0xa1) || vint(d, false) != d->track) {
   d->io->position= after;
   continue;
  }
  take(d, h, sizeof(h));
  const uz n= e.end - d->io->position;
  const u8 *data= here(d, n);
  if(!data) {
   if(n > d->room) {
    free(d->block);
    d->block= malloc(d->room= n);
   }
   take(d, d->block, n);
   data= d->block;
  }
  d->io->position= after;
  if(d->fail != mediaok) break;
  const int frames= opuslen(data, (int)n);
  if(frames <= 0) return badmedia;
  const i64 at= llrint((double)((i64)d->time + (i16)readbe16(h)) * (double)d->scale * 48e-6);
  if(!d->started) d->origin= at;
  d->started= true;
  const i64 sample= at - d->origin - d->delay;
  if(sample + frames <= d->from) continue;
  *packet= (pktview){.data= data, .tssamples= sample, .frames= (u32)frames, .opusbytes= (u32)n, .trimend= (u32)((pad * 48 + 500'000) / 1'000'000)};
  return mediaok;
 }
 return d->fail == mediaok ? mediaeof : d->fail;
}
static mstatus webmseek(void *state, u64 sample) {
 webm *d= state;
 const i64 from= (i64)sample - 12000;
 const double want= (double)(from + d->origin + d->delay) / (double)d->scale / 48e-6;
 cue best= {.at= d->first};
 for(uz i= 0; i < d->count; ++i)
  if((double)d->cues[i].time <= want && d->cues[i].time >= best.time) best= d->cues[i];
 d->from= from;
 d->io->position= best.at;
 return d->fail;
}
static mstatus webmopen(void *state, const demuxin *source, mediainfo *info) {
 webm *d= state;
 double length= 0;
 u64 time= 0;
 *d= (webm){.io= source->io, .size= source->size, .scale= 1'000'000, .from= i64min};
 for(ebml e; !d->first && element(d, d->size, &e); d->io->position= e.end) switch(e.id) {
  case 0x18538067: d->segment= e.data; [[fallthrough]];
  case 0x1549a966:
  case 0x1654ae6b:
  case 0x1c53bb6b:
  case 0xbb:
  case 0xb7: e.end= e.data; break;
  case 0x2ad7b1: d->scale= number(d, &e); break;
  case 0x4489: length= real(d, &e); break;
  case 0xae: readtrack(d, e.end, info); break;
  case 0xb3: time= number(d, &e); break;
  case 0xf1: note(d, time, d->segment + number(d, &e)); break;
  case 0x1f43b675: e.end= d->first= e.start; break;
  }
 if(d->fail != mediaok) return d->fail;
 if(!d->first || !d->track) return nosource;
 pktview packet;
 const mstatus status= webmnext(d, &packet);
 if(status != mediaok) return status;
 const double ms= length * (double)d->scale / 1e6 - (double)d->origin / 48;
 if(ms > 0) info->durms= llrint(ms);
 d->io->position= d->first;
 return d->fail;
}
static void webmclose(void *state) {
 webm *d= state;
 free(d->cues);
 free(d->block);
}
const demuxops webmops= {sizeof(webm), webmopen, webmclose, webmseek, webmnext};
