// SPDX-License-Identifier: Apache-2.0
#include "../codec/demux.h"
#include "opus.h"
#include "effects.h"
#include "grow.h"
#include <math.h>
#include <string.h>
typedef struct meter {
 struct tally {
  size_t count;
  double squares[2], envelope[2][envbins], first[2][bandcount], second[2][bandcount];
 } now;
 metersnap done;
 bool ready, on;
} meter;
static constexpr size_t length= 9600;
typedef double d4 [[gnu::vector_size(32)]];
static const double coeffs[bandcount]= {1.999732275819124, 1.998929174952731, 1.995717846477207, 1.982889722747621, 1.931851652578137, 1.732050807568877, 1, 0};
static void finish(meter *m) {
 const struct tally *t= &m->now;
 metersnap *d= &m->done;
 *d= (metersnap){};
 for(size_t ch= 0; ch < 2; ++ch) {
  d->rms[ch]= (float)sqrt(t->squares[ch] / length);
  for(size_t i= 0; i < envbins; ++i) {
   d->envelope[ch][i]= (float)t->envelope[ch][i];
   d->maxpeak[ch]= fmaxf(d->maxpeak[ch], d->envelope[ch][i]);
  }
  for(size_t i= 0; i < bandcount; ++i) {
   const double a= t->first[ch][i], b= t->second[ch][i];
   d->probes[ch][i]= (float)(2 * sqrt(fmax(0, a * a + b * b - coeffs[i] * a * b)) / length);
  }
 }
 m->ready= true;
 m->now= (struct tally){};
}
static void meterpush(meter *m, const float *pcm) {
 if(!m->on || m->ready) return;
 struct tally *t= &m->now;
 for(size_t ch= 0; ch < 2; ++ch) {
  d4 k[2], a[2], b[2];
  memcpy(k, coeffs, sizeof(k));
  memcpy(a, t->first[ch], sizeof(a));
  memcpy(b, t->second[ch], sizeof(b));
  double squares= t->squares[ch];
  for(size_t i= 0; i < framelen; ++i) {
   const double x= (double)pcm[2 * i + ch];
   double *top= &t->envelope[ch][(t->count + i) / (length / envbins)];
   squares+= x * x;
   if(fabs(x) > *top) *top= fabs(x);
   for(size_t half= 0; half < 2; ++half) {
    const d4 next= x + k[half] * a[half] - b[half];
    b[half]= a[half];
    a[half]= next;
   }
  }
  t->squares[ch]= squares;
  memcpy(t->first[ch], a, sizeof(a));
  memcpy(t->second[ch], b, sizeof(b));
 }
 t->count+= framelen;
 if(t->count == length) finish(m);
}
typedef struct effects {
 equalizer eq;
 lowpass low;
 lfo rotation, tremolo;
 fxdistort distortion;
 vibrato vibrato;
 reverb reverb;
 stereomix mix;
 int volume;
 bool distorted, mixed;
} effects;
typedef struct ramp { int left, size; } ramp;
enum { warm= 6 };
struct mediapipe {
 mediain *input;
 mediademux *demuxer;
 const mediainfo *info;
 opusrx *decoder;
 opustx *encoder;
 struct spare { effects from, to; } *spare;
 struct past {
  uint8_t *data;
  uint32_t size, cap;
 } past[warm];
 effects fx;
 tape *tapes;
 stretcher *stretch;
 meter meter;
 ramp ramp;
 float *pending, last[2];
 size_t cap, at, have;
 double step, tempo;
 unsigned fade, fading, glide, seen;
 int bitrate;
 uint64_t target, pos, end;
 int64_t lenms, decoded, passed;
 bool queued, primed, draining, eof, cut, pass, passing;
};
static thread_local float frame[mixlen], work[5760 * 2];
static thread_local uint8_t opus[opusmost];
static uint64_t atms(int64_t ms) { return (uint64_t)ms * (pcmrate / 1000); }
static bool dry(const mediapipe *p) {
 const effects *fx= &p->fx;
 return fx->volume == 100 && !p->stretch && fx->reverb.mix == 0 && fx->low.smoothing <= 1 && fx->rotation.hz == 0 && !fx->distorted && !fx->vibrato.on && fx->tremolo.depth == 0 &&
        !fx->eq.on && !fx->mixed && !p->meter.on && !p->fading && !p->ramp.left;
}
static bool canpass(const mediapipe *p) { return p->info->codec == codecopus && p->info->channels == 2 && !p->info->gain; }
static mstatus tooearly(const mediapipe *p, const char **why) {
 return p->lenms > 2000 && p->pos < atms(p->lenms - 2000) ? blame(why, nonetwork, "media ended too early") : mediaok;
}
static mstatus readerror(const char **why, mstatus status) {
 return blame(why, status, status == noaccess ? "source refused the audio" : status == nonetwork || status == timedout ? "media read failed" : "bad media data");
}
static void droptapes(mediapipe *p) {
 free(p->tapes);
 p->tapes= p->fx.reverb.tape= nullptr;
}
static void meterzero(mediapipe *p) {
 p->meter.ready= false;
 p->meter.now= (struct tally){};
}
static void fxzero(mediapipe *p) {
 effects *fx= &p->fx;
 eqreset(&fx->eq);
 fx->low.warm= false;
 fx->rotation.phase= fx->tremolo.phase= 0;
 memset(&fx->vibrato, 0, offsetof(vibrato, hz));
 if(fx->reverb.mix == 0) droptapes(p);
 else *fx->reverb.tape= (tape){};
 meterzero(p);
 p->fading= p->glide= 0;
 p->queued= p->draining= false;
 if(p->stretch && p->step == 1 && p->tempo == 1) {
  free(p->stretch);
  p->stretch= nullptr;
 }
 if(!p->stretch) return;
 p->stretch->step= p->step;
 p->stretch->tempo= p->tempo;
 stzero(p->stretch);
}
static void freepcm(mediapipe *p) {
 free(p->decoder);
 free(p->encoder);
 free(p->spare);
 free(p->pending);
 p->decoder= nullptr;
 p->encoder= nullptr;
 p->spare= nullptr;
 p->pending= nullptr;
 p->cap= 0;
}
static void pcmzero(mediapipe *p) {
 const mediainfo *info= p->info;
 if(p->encoder) {
  if(p->decoder) opusback(p->decoder);
  opusreset(p->encoder);
  return;
 }
 p->decoder= info->codec == codecopus ? opusdec((uint8_t)info->channels, info->gain) : nullptr;
 p->encoder= opusenc(p->bitrate);
}
static void copyfx(const mediapipe *p, effects *to, const effects *from) {
 *to= *from;
 if(from->reverb.mix == 0) return;
 to->reverb.tape= p->tapes + (to == &p->spare->to ? 2 : 1);
 *to->reverb.tape= *from->reverb.tape;
}
static void startfade(mediapipe *p) {
 if(!p->primed || !p->fade || p->queued || p->fading == p->fade) return;
 if(!p->encoder) pcmzero(p);
 if(!p->spare) p->spare= malloc(sizeof(*p->spare));
 copyfx(p, p->fading ? &p->spare->to : &p->spare->from, &p->fx);
 p->queued= p->fading;
 if(!p->fading) p->fading= p->fade;
}
static void eat(mediapipe *p, size_t frames) {
 if(frames > p->have) frames= p->have;
 p->at+= frames;
 p->have-= frames;
 if(p->have) return;
 free(p->pending);
 p->pending= nullptr;
 p->at= p->cap= 0;
}
static void push(mediapipe *p, const float *samples, size_t frames) {
 if((p->at + p->have + frames) * 2 > p->cap) {
  if(p->at) memmove(p->pending, p->pending + p->at * 2, p->have * 2 * sizeof(float));
  p->at= 0;
  if((p->have + frames) * 2 > p->cap) p->pending= growarray(p->pending, &p->cap, (p->have + frames) * 2, 2048, sizeof(float));
 }
 memcpy(p->pending + (p->at + p->have) * 2, samples, frames * 2 * sizeof(float));
 p->have+= frames;
}
static void pad(size_t frames) { memset(frame + frames * 2, 0, (framelen - frames) * 2 * sizeof(float)); }
static float *nextpcm(const mediapipe *p) {
 float *pcm= p->pending + p->at * 2;
 if(p->have >= framelen) return pcm;
 memcpy(frame, pcm, p->have * 2 * sizeof(float));
 pad(p->have);
 return frame;
}
static bool keep(mediapipe *p, const pktview *packet) {
 if(!(*(const uint8_t *)packet->data & 4) || packet->frames != framelen) return false;
 struct past *to= &p->past[p->seen++ % warm];
 to->size= packet->opusbytes;
 if(to->size > to->cap) {
  free(to->data);
  to->data= malloc(to->cap= to->size);
 }
 memcpy(to->data, packet->data, to->size);
 return true;
}
static void decode(mediapipe *p, const pktview *packet) {
 const uint32_t channels= p->info->channels;
 const size_t frames= packet->frames;
 const float *samples= packet->data;
 if(p->info->codec == codecopus) {
  if(!keep(p, packet)) p->seen= 0;
  decopus(p->decoder, packet->data, (int)packet->opusbytes, work);
  samples= work;
 }
 if(channels == 1) {
  for(size_t i= frames; i--;) work[2 * i]= work[2 * i + 1]= samples[i];
  samples= work;
 }
 int64_t start= packet->tssamples, from= 0, to= (int64_t)frames - packet->trimend;
 if(p->decoded != INT64_MIN && llabs(start - p->decoded) <= 96) start= p->decoded;
 p->decoded= start + (int64_t)frames;
 if((int64_t)p->target >= start) {
  from= (int64_t)p->target - start;
  if(from < (int64_t)frames && canpass(p)) from= 120;
 }
 if(p->end && start + to >= (int64_t)p->end) {
  to= (int64_t)p->end - start;
  p->eof= p->cut= true;
 }
 if(from < to) push(p, samples + from * 2, (size_t)(to - from));
}
static mstatus fill(mediapipe *p, size_t want, const char **why) {
 while(p->have < want && !p->eof) {
  if(p->end && p->pos + p->have >= p->end) {
   p->eof= p->cut= true;
   break;
  }
  pktview packet;
  const mstatus status= demuxnext(p->demuxer, &packet);
  if(status == mediaeof) {
   p->eof= true;
   break;
  }
  if(status != mediaok) return readerror(why, status);
  decode(p, &packet);
 }
 return p->eof && !p->have && !p->cut ? tooearly(p, why) : mediaok;
}
static mstatus move(mediapipe *p, uint64_t sample, const char **why) {
 const mstatus status= demuxseek(p->demuxer, sample);
 if(status != mediaok) return blame(why, status, "media seek failed");
 p->pass= canpass(p) && dry(p);
 p->passing= false;
 if(p->pass) freepcm(p);
 else pcmzero(p);
 p->at= p->have= 0;
 p->target= p->pos= sample;
 p->seen= 0;
 p->decoded= INT64_MIN;
 p->eof= p->cut= false;
 fxzero(p);
 return p->pass ? mediaok : fill(p, framelen, why);
}
void pipefree(mediapipe *p) {
 if(!p) return;
 demuxend(p->demuxer);
 freepcm(p);
 inputfree(p->input);
 for(int i= 0; i < warm; ++i) free(p->past[i].data);
 free(p->stretch);
 free(p->tapes);
 free(p);
}
mstatus pipeopen(const pipeopts *o, mediain *input, mediapipe **out, const char **why) {
 mediapipe *p= calloc(1, sizeof(*p));
 p->input= input;
 p->bitrate= o->bitrate;
 p->fade= o->fadelen;
 p->end= atms(o->endms);
 p->fx.volume= 100;
 mstatus status= demuxopen(input, o->track->lenms, &p->demuxer);
 if(status != mediaok) {
  if(status == nosource) *why= "unsupported media format";
  else readerror(why, status);
 } else {
  p->info= demuxinfo(p->demuxer);
  p->lenms= p->info->durms ? p->info->durms : o->track->lenms;
  status= move(p, atms(o->startms), why);
 }
 if(status == mediaok) *out= p;
 else pipefree(p);
 return status;
}
mstatus pipeseek(mediapipe *p, int64_t ms, const char **why) { return move(p, atms(ms), why); }
mstatus pipeend(mediapipe *p, int64_t endms, int64_t resumems, bool *more, const char **why) {
 const uint64_t resume= atms(resumems), end= atms(endms);
 *more= !end || resume < end;
 p->end= end;
 if(!*more) return mediaok;
 if(p->eof || resume != p->pos) return move(p, resume, why);
 if(end && end <= p->pos + p->have) {
  p->have= (size_t)(end - p->pos);
  p->eof= p->cut= true;
 }
 return mediaok;
}
static mstatus stoppass(mediapipe *p, const pktview *packet, const char **why) {
 p->pass= false;
 pcmzero(p);
 for(unsigned i= p->seen > warm ? p->seen - warm : 0; i < p->seen; ++i) decopus(p->decoder, p->past[i % warm].data, (int)p->past[i % warm].size, work);
 if(p->passing) p->decoded= p->passed;
 if(packet) decode(p, packet);
 if(!p->passing) return mediaok;
 const mstatus status= fill(p, framelen, why);
 if(status != mediaok) return status;
 opuswarm(p->encoder, nextpcm(p));
 eat(p, 120);
 return mediaok;
}
static void startpass(mediapipe *p, frameview *out) {
 const struct past *last= &p->past[(p->seen - 1) % warm];
 freepcm(p);
 fxzero(p);
 p->at= p->have= 0;
 p->pass= p->passing= true;
 p->passed= p->decoded;
 *out= (frameview){.data= last->data, .size= last->size, .samplepos= p->pos};
 p->pos+= framelen;
}
static mstatus passframe(mediapipe *p, frameview *out, const char **why) {
 if(!dry(p)) return stoppass(p, nullptr, why);
 if(p->end && p->pos >= p->end) return p->eof= true, mediaok;
 for(;;) {
  pktview packet;
  const mstatus status= demuxnext(p->demuxer, &packet);
  if(status == mediaeof) {
   p->eof= true;
   return tooearly(p, why);
  }
  if(status != mediaok) return readerror(why, status);
  const int64_t target= (int64_t)p->target, start= p->passing ? p->passed : packet.tssamples, end= start + framelen;
  if(llabs(packet.tssamples - start) > 96 || !keep(p, &packet)) return stoppass(p, &packet, why);
  if(!p->passing && (target ? start < target && end - packet.trimend <= (int64_t)p->pos : end <= 0)) continue;
  *out= (frameview){.data= packet.data, .size= packet.opusbytes, .samplepos= p->pos};
  p->passed= end;
  p->pos+= framelen;
  p->passing= p->primed= true;
  return mediaok;
 }
}
static mstatus ststep(mediapipe *p, size_t *got, const char **why) {
 stretcher *s= p->stretch;
 size_t n= 0;
 while((n+= stpull(s, frame + n * 2, framelen - n)) < framelen) {
  const bool over= p->draining && !s->tailed;
  const size_t need= over ? framelen - n : stneed(s);
  const mstatus status= fill(p, need, why);
  if(status != mediaok) return status;
  if(!p->have && !s->tailed) break;
  if(!over) {
   const size_t used= stfeed(s, p->pending + p->at * 2, p->have, p->have < need);
   eat(p, used);
   p->pos+= used;
   continue;
  }
  float *to= frame + n * 2;
  const float *before= n ? to - 2 : p->last;
  const size_t count= p->have < need ? p->have : need, fade= count < 96 ? count : 96;
  memcpy(to, p->pending + p->at * 2, count * 2 * sizeof(float));
  const float jump[2]= {before[0] - to[0], before[1] - to[1]};
  for(size_t i= 0; i < fade * 2; ++i) to[i]+= jump[i & 1] * (1 - (float)(i / 2) / (float)fade);
  eat(p, count);
  p->pos+= count;
  n+= count;
  free(s);
  p->stretch= nullptr;
  p->draining= false;
  break;
 }
 pad(n);
 *got= n;
 return mediaok;
}
static void run(effects *fx, float *pcm) {
 if(fx->low.smoothing > 1) smooth(pcm, &fx->low);
 if(fx->mixed) mix(pcm, &fx->mix);
 if(fx->rotation.hz != 0) rotate(pcm, &fx->rotation);
 if(fx->distorted) distort(pcm, &fx->distortion);
 if(fx->vibrato.on) vibrate(pcm, &fx->vibrato);
 if(fx->tremolo.depth != 0) tremolo(pcm, &fx->tremolo);
 if(fx->eq.on) equalize(pcm, &fx->eq);
 if(fx->reverb.mix != 0) reverbrun(pcm, &fx->reverb);
 const float volume= (float)fx->volume / 100;
 for(size_t i= 0; i < mixlen; ++i) pcm[i]= clamp1(pcm[i] * volume);
}
static void crossfade(mediapipe *p, float *pcm) {
 memcpy(work, pcm, sizeof(frame));
 run(p->queued ? &p->spare->to : &p->fx, pcm);
 run(&p->spare->from, work);
 const float total= (float)(p->fade * framelen), done= (float)((p->fade - p->fading) * framelen);
 for(size_t i= 0; i < mixlen; ++i) pcm[i]= work[i] + (pcm[i] - work[i]) * ((done + (float)(i / 2 + 1)) / total);
 if(--p->fading) return;
 if(p->queued) {
  copyfx(p, &p->spare->from, &p->spare->to);
  p->queued= false;
  p->fading= p->fade;
  return;
 }
 free(p->spare);
 p->spare= nullptr;
 if(p->fx.reverb.mix == 0) droptapes(p);
}
void piperamp(mediapipe *p, unsigned ms, bool in) {
 ramp *r= &p->ramp;
 const int size= (int)atms(ms), loud= r->left < 0 ? -r->left : r->size - r->left, gain= r->left ? (int)((int64_t)loud * size / r->size) : in ? 0 : size;
 *r= (ramp){in ? size - gain : -gain, size};
}
int ramping(const mediapipe *p) { return p->ramp.left; }
static void runramp(ramp *r, float *pcm) {
 int left= abs(r->left);
 const bool in= r->left > 0;
 const float step= 1 / (float)r->size;
 for(size_t i= 0; r->left && i < mixlen; i+= 2) {
  const float gain= (float)(in ? r->size - left : left) * step;
  pcm[i]*= gain;
  pcm[i + 1]*= gain;
  left-= left > 0;
 }
 r->left= in ? left : -left;
}
mstatus pipenext(mediapipe *p, frameview *out, const char **why) {
 mstatus status= mediaok;
 *out= (frameview){};
 if(!p->pass && p->seen && p->have < framelen && !p->eof && canpass(p) && dry(p)) {
  startpass(p, out);
  return mediaok;
 }
 if(p->pass) {
  status= passframe(p, out, why);
  if(status != mediaok || p->pass) return status;
 }
 const uint64_t pos= p->pos;
 const bool stretched= p->stretch;
 size_t got= framelen;
 if(p->glide) {
  p->stretch->step+= (p->step - p->stretch->step) / p->glide;
  p->stretch->tempo+= (p->tempo - p->stretch->tempo) / p->glide;
  p->draining= !--p->glide && p->step == 1 && p->tempo == 1;
 }
 if(stretched) status= ststep(p, &got, why);
 else {
  status= fill(p, framelen, why);
  got= p->have;
 }
 if(status != mediaok || !got) return status;
 float *pcm= stretched ? frame : nextpcm(p);
 memcpy(p->last, pcm + mixlen - 2, sizeof(p->last));
 if(p->fading) crossfade(p, pcm);
 else run(&p->fx, pcm);
 p->primed= true;
 runramp(&p->ramp, pcm);
 const int size= encopus(p->encoder, pcm, opus);
 meterpush(&p->meter, pcm);
 *out= (frameview){.data= opus, .size= (size_t)size, .samplepos= pos};
 if(stretched) return mediaok;
 eat(p, framelen);
 p->pos+= framelen;
 return mediaok;
}
void pipevol(mediapipe *p, int volume) {
 if(volume != p->fx.volume) startfade(p);
 p->fx.volume= volume;
}
void piperate(mediapipe *p, int bitrate) {
 p->bitrate= bitrate;
 if(p->encoder) opusrate(p->encoder, bitrate);
}
void pipeease(mediapipe *p, unsigned frames) {
 if(p->fading) p->fading= (p->fading * frames + p->fade - 1) / p->fade;
 if(!p->fading) p->queued= false;
 if(!p->fading && p->fx.reverb.mix == 0) droptapes(p);
 p->fade= frames;
 if(p->glide > frames) p->glide= frames ? frames : 1;
}
static void setspeed(mediapipe *p, fxtime t) {
 const double step= (double)t.pitch * (double)t.rate, tempo= (double)t.speed / (double)t.pitch;
 const bool plain= step == 1 && tempo == 1;
 if(!p->stretch && plain) return;
 if(!p->stretch) {
  p->stretch= calloc(1, sizeof(*p->stretch));
  p->stretch->step= p->stretch->tempo= 1;
  stzero(p->stretch);
 }
 p->step= step;
 p->tempo= tempo;
 p->glide= p->primed && (p->stretch->step != step || p->stretch->tempo != tempo) ? p->fade : 0;
 p->draining= plain && !p->glide;
 if(p->glide) return;
 p->stretch->step= step;
 p->stretch->tempo= tempo;
}
void pipeflt(mediapipe *p, const fltset *v) {
 static const fxdistort clean= {0, 1, 0, 1, 0, 1, 0, 1};
 static const stereomix plain= {1, 0, 0, 1};
 const unsigned on= v->present;
 effects *fx= &p->fx;
 if(on & 1U << verbflt && !p->tapes) {
  p->tapes= calloc(3, sizeof(*p->tapes));
  fx->reverb.tape= p->tapes;
 }
 startfade(p);
 fx->low.smoothing= on & 1U << lowflt ? v->smoothing : 1;
 fx->low.warm&= fx->low.smoothing > 1;
 if(on & 1U << verbflt) reverbset(&fx->reverb, &v->reverb);
 else {
  fx->reverb.mix= 0;
  if(!p->fading) droptapes(p);
 }
 fx->mix= v->channelmix;
 fx->mixed= on & 1U << mixflt && memcmp(&fx->mix, &plain, sizeof(plain));
 fx->distortion= v->distortion;
 fx->distorted= on & 1U << distflt && memcmp(&fx->distortion, &clean, sizeof(clean));
 fx->rotation.hz= on & 1U << rotflt ? v->rotation : 0;
 fx->tremolo.hz= v->tremolo.frequency;
 fx->tremolo.depth= on & 1U << tremflt ? v->tremolo.depth : 0;
 if(!fx->vibrato.on) memset(&fx->vibrato, 0, offsetof(vibrato, hz));
 fx->vibrato.on= on & 1U << vibflt && v->vibrato.depth > 0;
 fx->vibrato.hz= v->vibrato.frequency;
 fx->vibrato.depth= v->vibrato.depth;
 eqset(&fx->eq, v->gains);
 setspeed(p, on & 1U << timeflt ? v->timescale : (fxtime){1, 1, 1});
}
void levelson(mediapipe *p, bool on) {
 if(p->meter.on != on) meterzero(p);
 p->meter.on= on;
}
const metersnap *lvltake(mediapipe *p) {
 const bool ready= p->meter.ready;
 p->meter.ready= false;
 return ready ? &p->meter.done : nullptr;
}
