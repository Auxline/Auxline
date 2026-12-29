// SPDX-License-Identifier: Apache-2.0
#include "audio/audio.h"
static const double turn= 2 * mpi;
typedef struct wave { d4 sin, cos, dsin, dcos; } wave;
static wave spin(double phase, double step) {
 wave w;
 sincos(phase + step * (d4){0, 1, 2, 3}, &w.sin, &w.cos);
 sincos(4 * step - (d4){}, &w.dsin, &w.dcos);
 return w;
}
static d4 next(wave *w) {
 const d4 now= w->sin;
 w->sin= now * w->dcos + w->cos * w->dsin;
 w->cos= w->cos * w->dcos - now * w->dsin;
 return now;
}
static void gain(float *pcm, d4 left, d4 right) {
 const f4 l= vconv(left, f4), r= vconv(right, f4);
 store8(pcm, load8(pcm) * shuf(l, r, 0, 4, 1, 5, 2, 6, 3, 7));
}
void rotate(float *pcm, lfo *l) {
 const double step= remainder(turn * (double)l->hz / pcmrate, turn);
 wave w= spin(l->phase, step);
 for(uz i= 0; i < mixlen; i+= 8) {
  const d4 x= next(&w);
  gain(pcm + i, (x + 1) * 0.5, (1 - x) * 0.5);
 }
 l->phase= remainder(l->phase + step * framelen, turn);
}
void tremolo(float *pcm, lfo *l) {
 const double step= remainder(turn * (double)l->hz / pcmrate, turn), half= (double)l->depth * 0.5;
 wave w= spin(l->phase, step);
 for(uz i= 0; i < mixlen; i+= 8) {
  const d4 x= 1 - half + half * next(&w);
  gain(pcm + i, x, x);
 }
 l->phase= remainder(l->phase + step * framelen, turn);
}
void distort(float *pcm, const fxdistort *d) {
 for(uz i= 0; i < mixlen; i+= 4) {
  f4 x;
  d4 s, c, t, u, v;
  memcpy(&x, pcm + i, sizeof(x));
  sincos(vconv(x * d->sinscale, d4), &s, &v);
  sincos(vconv(x * d->cosscale, d4), &v, &c);
  sincos(vconv(x * d->tanscale, d4), &t, &u);
  x= d->offset + d->scale * (d->sinoffset + vconv(s, f4)) * (d->cosoffset + vconv(c, f4)) * (d->tanoffset + vconv(t / u, f4));
  for(uz j= 0; j < 4; ++j) pcm[i + j]= clamp1(x[j]);
 }
}
void vibrate(float *pcm, vibrato *v) {
 const double step= turn * (double)v->hz / pcmrate;
 const float depth= v->depth;
 wave w= spin(v->phase, step);
 u32 at= v->at;
 d4 x= {};
 for(uz i= 0; i < mixlen; i+= 2) {
  if(i % 8 == 0) x= next(&w);
  const float delay= (float)((x[i / 2 % 4] + 1) * 0.5) * depth * (vibsize / 2) + 3;
  float back= (float)at - 1 - delay;
  if(back < 0) back+= vibsize;
  if(back >= vibsize) back-= vibsize;
  const u32 from= (u32)back;
  const float t= back - (float)from;
  const f2 *y= v->ring + from, a= 0.5f * (y[3] - y[0]) + 1.5f * (y[1] - y[2]), b= (y[0] - 2.5f * y[1]) + (2.0f * y[2] - 0.5f * y[3]), c= 0.5f * (y[2] - y[0]);
  const f2 out= ((a * t + b) * t + c) * t + y[1];
  memcpy(v->ring + at, pcm + i, sizeof(f2));
  if(at < 3) v->ring[vibsize + at]= v->ring[at];
  if(++at == vibsize) at= 0;
  memcpy(pcm + i, &out, sizeof(out));
 }
 v->phase= remainder(v->phase + step * framelen, turn);
 v->at= at;
}
void smooth(float *pcm, lowpass *l) {
 const float k= 1 / l->smoothing;
 f2 last= l->last, x;
 if(!l->warm) memcpy(&last, pcm, sizeof(last));
 for(uz i= 0; i < mixlen; i+= 2) {
  memcpy(&x, pcm + i, sizeof(x));
  last+= (x - last) * k;
  memcpy(pcm + i, &last, sizeof(last));
 }
 l->last= last;
 l->warm= true;
}
void mix(float *pcm, const stereomix *m) {
 for(uz i= 0; i < mixlen; i+= 2) {
  const double l= (double)pcm[i], r= (double)pcm[i + 1];
  pcm[i]= clamp1((float)(l * (double)m->ll + r * (double)m->rl));
  pcm[i + 1]= clamp1((float)(l * (double)m->lr + r * (double)m->rr));
 }
}
static constexpr uz lengths[verblines]= {1423, 1877, 2237, 2591};
void reverbset(reverb *r, const fxreverb *to) {
 for(uz i= 0; i < verblines; ++i) r->feedback[i]= exp2f(-9.9657843f * (float)lengths[i] / ((float)pcmrate * to->decay));
 r->mix= to->mix;
 r->damping= to->damping * 0.95f;
}
void reverbrun(float *pcm, reverb *r) {
 tape *t= r->tape;
 const f4 feedback= r->feedback;
 const float wet= r->mix, damping= r->damping;
 f4 filtered= t->filtered;
 float *at[verblines], *ends[verblines], *start= t->samples;
 for(uz i= 0; i < verblines; ++i) {
  at[i]= start + t->at[i];
  start+= lengths[i];
  ends[i]= start;
 }
 for(uz i= 0; i < mixlen; i+= 2) {
  const f4 late= {*at[0], *at[1], *at[2], *at[3]};
  filtered= late + (filtered - late) * damping;
  const f4 pairs= shuf(filtered, filtered, 0, 0, 2, 2) + shuf(filtered, -filtered, 1, 5, 3, 7);
  const f4 mixed= shuf(pairs, pairs, 0, 1, 0, 1) + shuf(pairs, -pairs, 2, 3, 6, 7);
  const float left= pcm[i], right= pcm[i + 1];
  const f4 stored= 0.5f * ((f4){left, right, -left, -right} + mixed * feedback);
  for(uz line= 0; line < verblines; ++line) {
   *at[line]++= stored[line];
   if(at[line] == ends[line]) at[line]-= lengths[line];
  }
  pcm[i]= left + (0.5f * (late[0] + late[1] - late[2] - late[3]) - left) * wet;
  pcm[i + 1]= right + (0.5f * (late[0] - late[1] + late[2] - late[3]) - right) * wet;
 }
 t->filtered= filtered;
 for(uz i= 0; i < verblines; ++i) t->at[i]= (uz)(at[i] + lengths[i] - ends[i]);
}
static float ka[eqbands];
static f8 kb[4], kg[4];
static void setband(uz band, double center) {
 const double middle= cos(2 * mpi * center / pcmrate), angle= 2 * mpi * center / 1.2599210498948732 / pcmrate, edge= cos(angle), slope= sin(angle) * sin(angle);
 const double shared= 0.5 * middle * middle - edge * middle + 0.5, a= shared - slope, b= edge * edge + 0.5 * middle * middle - edge * middle - 0.5 + slope;
 const double vertex= -b / (2 * a), spread= sqrt(-(0.25 * a - b * b / (4 * a)) / a), root= fmin(vertex - spread, vertex + spread);
 ka[band]= (float)(2 - 4 * root);
 for(uz lane= 2 * band % 8; lane < 2 * band % 8 + 2; ++lane) {
  kb[band / 4][lane]= (float)(2 * root);
  kg[band / 4][lane]= (float)(2 * (0.5 + root) * middle);
 }
}
static void prepare(void) {
 for(uz band= 0; band < eqbands; ++band) setband(band, ((const double[]){25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000, 6300, 10000, 16000})[band]);
}
void eqreset(equalizer *e) {
 memset(e->in, 0, sizeof(e->in));
 memset(e->out, 0, sizeof(e->out));
}
void eqset(equalizer *e, const float gains[eqbands]) {
 static onceflag once= {};
 const bool was= e->on;
 doonce(&once, prepare);
 e->on= false;
 for(uz i= 0; i < eqbands; ++i) {
  e->on|= gains[i] != 0;
  e->gains[2 * i]= e->gains[2 * i + 1]= gains[i] * ka[i];
 }
 if(was != e->on) eqreset(e);
}
void equalize(float *pcm, equalizer *e) {
 f8 gains[4], y1[4], y2[4];
 f2 x1, x2;
 memcpy(gains, e->gains, sizeof(gains));
 memcpy(y2, e->out[0], sizeof(y2));
 memcpy(y1, e->out[1], sizeof(y1));
 memcpy(&x2, e->in[0], sizeof(x2));
 memcpy(&x1, e->in[1], sizeof(x1));
 for(uz i= 0; i < mixlen; i+= 8) {
  f8 sum[4]= {};
  for(uz j= 0; j < 4; ++j) {
   f2 x;
   memcpy(&x, pcm + i + 2 * j, sizeof(x));
   const f2 delta= x - x2;
   const f8 wide= shuf(delta, delta, 0, 1, 0, 1, 0, 1, 0, 1);
   for(uz k= 0; k < 4; ++k) {
    const f8 y= kg[k] * y1[k] + (wide - kb[k] * y2[k]);
    y2[k]= y1[k];
    y1[k]= y;
    sum[j]+= y * gains[k];
   }
   x2= x1;
   x1= x;
  }
  turn2(sum);
  const f8 all= load8(pcm + i) + (sum[0] + sum[1] + (sum[2] + sum[3]));
  for(uz j= 0; j < 8; ++j) pcm[i + j]= clamp1(all[j]);
 }
 memcpy(e->out[0], y2, sizeof(y2));
 memcpy(e->out[1], y1, sizeof(y1));
 memcpy(e->in[0], &x2, sizeof(x2));
 memcpy(e->in[1], &x1, sizeof(x1));
}
static constexpr uz seek= 384, piece= hop + overlap, half= overlap / 2, lags= seek / 2;
void stzero(stretcher *s) { *s= (stretcher){.step= s->step, .tempo= s->tempo, .at= 1}; }
uz stneed(const stretcher *s) {
 const uz used= (uz)(s->skip + hop * s->tempo);
 return s->tempo == 1 ? 1 : used > piece + seek ? used : piece + seek;
}
static float *grow(stretcher *s, uz count) {
 const uz past= s->at - 1;
 memmove(s->out, s->out + past * 2, (s->ready - past) * 2 * sizeof(float));
 s->at= 1;
 s->ready+= count - past;
 return s->out + (s->ready - count) * 2;
}
static float pair(const float *x) { return x[0] + x[1] + (x[2] + x[3]); }
static uz bestoff(const float *tail, const float *in) {
 float want[half], mono[half + lags], top= -__builtin_inff();
 double energy= 1e-9;
 uz best= 0;
 for(uz i= 0; i < half; ++i) want[i]= pair(tail + i * 4);
 for(uz i= 0; i < half + lags; ++i) mono[i]= pair(in + i * 4);
 for(uz i= 0; i < half; ++i) energy+= (double)(mono[i] * mono[i]);
 for(uz at= 0; at < lags; at+= 64) {
  f8 match[8]= {};
  for(uz i= 0; i < half; ++i)
   for(uz v= 0; v < 8; ++v) match[v]+= load8(mono + at + i + v * 8) * want[i];
  for(uz lane= 0; lane < 64; ++lane) {
   const float *x= mono + at + lane, m= match[lane / 8][lane % 8], score= m * fabsf(m) / (float)energy;
   if(score > top) {
    top= score;
    best= at + lane;
   }
   energy+= (double)(x[half] * x[half]) - (double)(*x * *x);
  }
 }
 return best * 2;
}
uz stfeed(stretcher *s, const float *in, uz have, bool last) {
 if(!s->ready) {
  memcpy(s->out, in, sizeof(f2));
  s->ready= 1;
 }
 if(s->tempo == 1 || last) {
  if(!s->tailed) {
   const uz count= have < hop ? have : hop;
   memcpy(grow(s, count), in, count * 2 * sizeof(float));
   return count;
  }
  memcpy(grow(s, overlap), s->tail, sizeof(s->tail));
  s->tailed= false;
  return s->keep;
 }
 const double skip= s->skip + hop * s->tempo;
 const uz used= (uz)skip, offset= s->tailed ? bestoff(s->tail, in) : 0, end= offset + piece;
 float *out= grow(s, hop);
 in+= offset * 2;
 memcpy(out, in, hop * 2 * sizeof(float));
 for(uz i= 0; s->tailed && i < overlap * 2; ++i) {
  const float weight= (float)(i / 2) / overlap;
  out[i]= s->tail[i] * (1 - weight) + in[i] * weight;
 }
 memcpy(s->tail, in + hop * 2, sizeof(s->tail));
 s->tailed= true;
 s->keep= end > used ? end - used : 0;
 s->skip= skip - (double)used;
 return used;
}
uz stpull(stretcher *s, float *to, uz count) {
 typedef int i4 simd(16);
 const float *in= s->out + (s->at - 1) * 2;
 d4 spots= s->phase + s->step * (d4){0, 1, 2, 3};
 uz n= 0;
 for(; n < count; n+= 4, spots+= 4 * s->step) {
  const i4 from= vconv(spots, i4);
  if(s->at + (uz)from[3] + 2 >= s->ready) break;
  const f4 part= vconv(spots - vconv(from, d4), f4);
  const f8 t= shuf(part, part, 0, 0, 1, 1, 2, 2, 3, 3);
  f8 w[4];
  for(uz i= 0; i < 4; ++i) w[i]= load8(in + from[i] * 2);
  turn2(w);
  const f8 a= 1.5f * (w[1] - w[2]) + 0.5f * (w[3] - w[0]), b= w[0] - 2.5f * w[1] + 2.0f * w[2] - 0.5f * w[3], c= 0.5f * (w[2] - w[0]);
  store8(to + n * 2, ((a * t + b) * t + c) * t + w[1]);
 }
 const int past= (int)spots[0];
 s->at+= (uz)past;
 s->phase= spots[0] - past;
 return n;
}
