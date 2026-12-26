// SPDX-License-Identifier: Apache-2.0
#include "audio/audio.h"
#include "codec/codec.h"
mstatus iocheck(const mediain *input) { return gaveup(input->cancel) ? cancelled : mediaok; }
mstatus ioexact(mediain *input, u8 *buffer, uz count) {
 while(count) {
  uz n;
  const mstatus status= input->ops->read(input, buffer, count, &n);
  if(status != mediaok) return status == mediaeof ? badmedia : status;
  buffer+= n;
  count-= n;
 }
 return mediaok;
}
void inputfree(mediain *input) {
 if(input) input->ops->destroy(input);
}
struct mediademux {
 alignas(max_align_t) const demuxops *ops;
 mediainfo info;
};
static const demuxops *pick(const u8 *head) {
 const u32 magic= readbe32(head);
 if(magic == 0x1a45dfa3) return &webmops;
 if(!memcmp(head + 4, "ftyp", 4)) return &aacops;
 return magic >> 21 == 0x7ff || !memcmp(head, "ID3", 3) ? &mp3ops : nullptr;
}
mstatus demuxopen(mediain *io, i64 wantms, mediademux **out) {
 demuxin source= {.io= io, .wantms= wantms};
 const demuxops *ops= io->ops->segments ? &aacops : nullptr;
 mstatus status= ops ? mediaok : io->ops->size(io, &source.size);
 if(status == mediaok && !ops) {
  u8 head[8];
  status= ioexact(io, head, sizeof(head));
  if(status == mediaok) ops= pick(head), status= ioseek(io, 0);
 }
 if(status != mediaok) return status;
 if(!ops) return nosource;
 mediademux *demuxer= calloc(1, sizeof(*demuxer) + ops->statesize);
 demuxer->ops= ops;
 status= ops->open(demuxer + 1, &source, &demuxer->info);
 if(status == mediaok) *out= demuxer;
 else demuxend(demuxer);
 return status;
}
void demuxend(mediademux *demuxer) {
 if(!demuxer) return;
 demuxer->ops->close(demuxer + 1);
 free(demuxer);
}
const mediainfo *demuxinfo(const mediademux *demuxer) { return &demuxer->info; }
mstatus demuxseek(mediademux *demuxer, u64 sample) { return demuxer->ops->seek(demuxer + 1, sample); }
mstatus demuxnext(mediademux *demuxer, pktview *packet) { return demuxer->ops->next(demuxer + 1, packet); }
static constexpr int taps= 64, radius= taps / 2;
typedef struct resamp resamp;
static constexpr u32 rows= pcmrate / 4;
struct resamp {
 unsigned rate, cycle, edge;
 resamp *next;
 alignas(32) float weights[][4][taps + 8];
};
static void fill(resamp *r) {
 const double cutoff= r->edge ? 1.09 : 0.94 * fmin(1, (double)pcmrate / r->rate), reach= radius - r->edge;
 for(unsigned i= 0; i < 4 * r->cycle; ++i) {
  const u64 at= (u64)i * r->rate, base= (u64)(i / 4) * r->rate / rows;
  float weights[taps]= {};
  double sum= 0;
  for(unsigned tap= r->edge; tap < taps - r->edge; ++tap) {
   const double distance= (int)tap - radius + 1 - (double)(at % pcmrate) / pcmrate, angle= mpi * distance;
   const double window= 0.42 + 0.5 * cos(angle / reach) + 0.08 * cos(2 * angle / reach);
   const double weight= window * (fabs(distance) < 1e-12 ? cutoff : sin(angle * cutoff) / angle);
   weights[tap]= (float)weight;
   sum+= weight;
  }
  for(int tap= 0; tap < taps; ++tap) r->weights[i / 4][i % 4][at / pcmrate - base + (unsigned)tap]= (float)((double)weights[tap] / sum);
 }
}
static const resamp *resampat(unsigned rate) {
 static mutex lock;
 static resamp *tables;
 mlock(&lock);
 resamp *r= tables;
 while(r && r->rate != rate) r= r->next;
 if(!r) {
  unsigned a= rows, b= rate;
  while(b) {
   const unsigned rest= a % b;
   a= b;
   b= rest;
  }
  const uz size= sizeof(*r) + rows / a * sizeof(*r->weights);
  r= calloc(1, size);
  *r= (resamp){.rate= rate, .cycle= rows / a, .edge= rate == 44100 ? 16 : 0, .next= tables};
  fill(r);
  tables= r;
 }
 munlock(&lock);
 return r;
}
static f8 half(f8 a, f8 b) { return shuf(a, b, 0, 2, 8, 10, 4, 6, 12, 14) + shuf(a, b, 1, 3, 9, 11, 5, 7, 13, 15); }
static void resample(const resamp *r, const float *in, u64 have, unsigned channels, u64 position, unsigned count, float *out) {
 alignas(32) float side[2][2 * framelen + 3 * taps];
 const u64 start= position * r->rate / pcmrate, lead= start < radius - 1 ? radius - 1 - start : 0;
 for(unsigned ch= 0; ch < 2; ++ch) {
  const float *from= in + ch * (channels - 1);
  for(uz i= 0; i < radius; i+= 8) store8(side[ch] + i, *from - (f8){});
  for(uz i= 0; i < have; i+= 8) {
   const f8 x= load8(from + channels * i), y= load8(from + channels * i + 7 * (channels - 1));
   store8(side[ch] + lead + i, channels == 1 ? x : shuf(x, y, 0, 2, 4, 6, 9, 11, 13, 15));
  }
  for(uz i= 0; i < taps + 16; i+= 8) store8(side[ch] + lead + have + i, from[channels * (have - 1)] - (f8){});
 }
 u64 row= position / 4;
 for(unsigned i= 0, at= (unsigned)(row % r->cycle); i < count; i+= 4, ++row, out+= 4 * channels) {
  const float *from= side[0] + (row * r->rate / rows - start), (*weights)[taps + 8]= r->weights[at];
  f8 left[4]= {}, right[4]= {};
  for(uz tap= r->edge; tap < taps + 8 - r->edge; tap+= 8) {
   const f8 x= load8(from + tap), y= load8(from + countof(side[0]) + tap);
   for(unsigned lane= 0; lane < 4; ++lane) {
    const f8 w= load8(weights[lane] + tap);
    left[lane]+= x * w;
    right[lane]+= y * w;
   }
  }
  const f8 a= half(half(left[0], right[0]), half(left[1], right[1])), b= half(half(left[2], right[2]), half(left[3], right[3]));
  const f8 all= shuf(a, b, 0, 1, 2, 3, 8, 9, 10, 11) + shuf(a, b, 4, 5, 6, 7, 12, 13, 14, 15);
  if(channels == 2) store8(out, all);
  else
   for(unsigned lane= 0; lane < 4; ++lane) out[lane]= all[2 * lane];
  if(++at == r->cycle) at= 0;
 }
}
static thread_local float buf[mixlen], work[4 * mixlen];
static void setlength(pcmfeed *p, u64 length) {
 p->length= length;
 p->total= (length * pcmrate + p->rate - 1) / p->rate;
}
static mstatus start(pcmfeed *p, mediainfo *info) {
 info->codec= codecpcm;
 info->channels= p->channels;
 p->cache= malloc((taps * p->channels + p->most * (1 + (p->rate > pcmrate))) * sizeof(*p->cache));
 if(p->rate != pcmrate) p->resampler= resampat(p->rate);
 return mediaok;
}
mstatus pcmopen(pcmfeed *p, u64 length, mediainfo *info) {
 setlength(p, length);
 info->durms= (i64)(length * 1000 / p->rate);
 return start(p, info);
}
mstatus pcmlive(pcmfeed *p, mediainfo *info) {
 p->length= p->total= i64max;
 return start(p, info);
}
mstatus pcmseek(void *state, u64 sample) {
 pcmfeed *p= state;
 p->position= sample < p->total ? sample : p->total;
 return mediaok;
}
static u64 edge(const pcmfeed *p, u64 position) {
 const u64 at= position * p->rate / pcmrate;
 return !p->resampler ? at : at < radius - 1 ? 0 : at - radius + 1;
}
static void drop(pcmfeed *p, u64 first, float *to, const float *from) {
 from+= (first - p->start) * p->channels;
 p->frames-= first - p->start;
 p->start= first;
 memcpy(to, from, p->frames * p->channels * sizeof(float));
}
static mstatus feed(pcmfeed *p) {
 float *out= work + p->frames * p->channels;
 const i64 from= (i64)(p->start + p->frames);
 i64 at;
 uz n;
 const mstatus status= p->more(p, out, &at, &n);
 if(status != mediaok) return status;
 const i64 end= at + (i64)n, to= end < (i64)p->length ? end : (i64)p->length;
 if(to <= from) return mediaok;
 if(from > at) memmove(out, out + (uz)(from - at) * p->channels, (uz)(to - from) * p->channels * sizeof(float));
 p->frames+= (uz)(to - from);
 return mediaok;
}
mstatus pcmnext(void *state, pktview *packet) {
 pcmfeed *p= state;
 while(p->position < p->total) {
  const u64 left= p->total - p->position;
  const unsigned count= left < framelen ? (unsigned)left : framelen;
  const u64 first= edge(p, p->position);
  u64 last= (p->position + count - 1) * p->rate / pcmrate + (p->resampler ? radius : 0);
  if(last >= p->length) last= p->length - 1;
  mstatus status= mediaok;
  if(first < p->start || first > p->start + p->frames) {
   status= p->jump(p, first);
   p->start= first;
   p->frames= 0;
  }
  const float *data= p->cache + (first - p->start) * p->channels;
  if(p->start + p->frames <= last) {
   drop(p, first, work, p->cache);
   while(status == mediaok && p->start + p->frames <= last) status= feed(p);
   drop(p, status == mediaok ? edge(p, p->position + count) : first, p->cache, work);
   data= work;
  }
  if(status == mediaeof) {
   setlength(p, p->start + p->frames);
   continue;
  }
  if(status != mediaok) return status;
  if(p->resampler) {
   resample(p->resampler, data, last - first + 1, p->channels, p->position, count, buf);
   data= buf;
  }
  *packet= (pktview){.data= data, .tssamples= (i64)p->position, .frames= count};
  p->position+= count;
  return mediaok;
 }
 return mediaeof;
}
