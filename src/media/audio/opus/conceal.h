// SPDX-License-Identifier: Apache-2.0
enum { con_capacity = 1200 };
struct conceal_progress {
 float noise[2], gain;
 unsigned cursor, missing, rng;
};
struct conceal {
 float ring[con_capacity][2];
 struct conceal_progress progress;
 int observed, period;
 float floor;
};
static void conceal_copy(float (*ring)[2], const float *out, int n, int ch) {
 if(ch == 2) memcpy(ring, out, (size_t)n * sizeof *ring);
 else
  for(int i = 0; i < n; i++) ring[i][0] = out[i];
}
static void conceal_record(struct conceal *s, const float *out, int n, int ch) {
 int count = min(n, con_capacity), skip = n - count;
 unsigned start = (s->progress.cursor + (unsigned)skip) % con_capacity;
 const int first = min(count, con_capacity - (int)start);
 conceal_copy(s->ring + start, out + ch * skip, first, ch);
 if(first < count) conceal_copy(s->ring, out + ch * (skip + first), count - first, ch);
 s->progress.cursor = start + (unsigned)count;
 if(s->progress.cursor >= con_capacity) s->progress.cursor -= con_capacity;
 s->observed = min(1920, s->observed + n);
 const int total = n * ch;
 const double loud = .0000161 * (double)total;
 double sum = 0;
 for(int i = 0; i < total; i++) {
  float x = out[i];
  sum += (double)x * (double)x;
  if(sum >= loud) break;
 }
 float rms = sqrtf((float)(sum / total));
 if(rms < .004f) s->floor = .9f * s->floor + .1f * rms;
 s->progress.missing = 0;
}
static float conceal_mono(const struct conceal *s, int i, int ch) {
 if(i < 0) i += con_capacity;
 return ch == 2 ? .5f * (s->ring[i][0] + s->ring[i][1]) : s->ring[i][0];
}
static void conceal_scan(struct conceal *s, int ch) {
 s->period = 0;
 s->progress.gain = 1;
 if(s->observed < 1200) return;
 typedef float sample8 [[gnu::vector_size(32)]];
 typedef double sum8 [[gnu::vector_size(64)]];
 float history[296];
 for(int j = 0; j < 296; j++) history[j] = conceal_mono(s, (int)s->progress.cursor - 1 - 4 * j, ch);
 double xx = 1e-10;
 for(int j = 0; j < 104; j++) xx += (double)(history[j] * history[j]);
 float best = .52f;
 for(int lag = 24; lag < 192; lag += 8) {
  sum8 xy = {}, yy = {1e-10, 1e-10, 1e-10, 1e-10, 1e-10, 1e-10, 1e-10, 1e-10};
  for(int j = 0; j < 104; j++) {
   sample8 b;
   __builtin_memcpy_inline(&b, history + j + lag, sizeof b);
   xy += __builtin_convertvector(history[j] * b, sum8);
   yy += __builtin_convertvector(b * b, sum8);
  }
  for(int k = 0; k < 8; k++) {
   int period = 4 * (lag + k);
   float rho = (float)(xy[k] / sqrt(xx * yy[k])) - .00014f * (float)period;
   if(rho > best) {
    s->period = period;
    best = rho;
   }
  }
 }
 double xy = 0, yy = 1e-10;
 for(int j = 0; j < 104; j++) {
  float b = history[j + 192];
  xy += (double)(history[j] * b);
  yy += (double)(b * b);
 }
 if((float)(xy / sqrt(xx * yy)) - .00014f * 768.f > best) s->period = 768;
}
static float conceal_noise(struct conceal *s, int c, float floor) {
 s->progress.rng = s->progress.rng * 1664525u + 1013904223u;
 const float white = (float)((int)(s->progress.rng >> 16) - 32768) / 32768.f;
 s->progress.noise[c] = .62f * s->progress.noise[c] + .38f * white;
 return floor * 2.9f * s->progress.noise[c];
}
static void conceal_pcm(struct conceal *s, float *out, int n, int ch, bool dtx) {
 if(!s->progress.missing) conceal_scan(s, ch);
 const float step = dtx ? .9985f : s->period ? .99978f : .99942f;
 const float floor = fminf(.0012f, s->floor);
 const int lag = s->period ? s->period : 151;
 const bool use_history = s->observed >= lag;
 unsigned here = s->progress.cursor, age = s->progress.missing;
 unsigned tap = here >= (unsigned)lag ? here - (unsigned)lag : here + con_capacity - (unsigned)lag;
 unsigned previous = here ? here - 1 : con_capacity - 1;
 float prior[2] = {s->ring[previous][0], s->ring[previous][1]}, gain = s->progress.gain;
 for(int i = 0; i < n; i++) {
  float blend = age < 96 ? mix_weights[age] : 1.f;
  for(int c = 0; c < ch; c++) {
   float tail = use_history ? s->ring[tap][c] : 0;
   if(!s->period) tail = .55f * tail + .45f * conceal_noise(s, c, fminf(.025f, fabsf(tail) * .7f));
   float comfort = conceal_noise(s, c, floor);
   float x = dtx ? gain * .94f * prior[c] + (1 - gain) * comfort : gain * tail + (1 - gain) * comfort;
   x = fmaxf(-1.f, fminf(1.f, prior[c] * (1 - blend) + x * blend));
   out[i * ch + c] = s->ring[here][c] = prior[c] = x;
  }
  gain *= step;
  here = here + 1 == con_capacity ? 0 : here + 1;
  tap = tap + 1 == con_capacity ? 0 : tap + 1;
  age++;
 }
 s->progress.cursor = here;
 s->progress.missing = age;
 s->progress.gain = gain;
}
static void conceal_join(struct conceal *s, float *out, int n, int ch) {
 if(!s->progress.missing) return;
 float predicted[240];
 int k = min(n, 120);
 const struct conceal_progress saved = s->progress;
 const unsigned start = saved.cursor;
 const int first = min(k, con_capacity - (int)start);
 float history[120][2];
 memcpy(history, s->ring + start, (size_t)first * sizeof *history);
 memcpy(history + first, s->ring, (size_t)(k - first) * sizeof *history);
 conceal_pcm(s, predicted, k, ch, false);
 memcpy(s->ring + start, history, (size_t)first * sizeof *history);
 memcpy(s->ring, history + first, (size_t)(k - first) * sizeof *history);
 s->progress = saved;
 for(int i = 0; i < k; i++) {
  float w = mix_weights[i];
  for(int c = 0; c < ch; c++) {
   int j = i * ch + c;
   out[j] = predicted[j] * (1 - w) + out[j] * w;
  }
 }
}
