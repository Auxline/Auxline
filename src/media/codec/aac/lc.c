// SPDX-License-Identifier: Apache-2.0
#include "lc.h"
#include "../../audio/vec.h"
#include "bytes.h"
#include "tables.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
enum { single, pair, bass = 3, extra, config, filler, last };
enum { noise = 13, eight = 2, pows = 8192 + 4 * 15 };
const uint32_t aacrates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
static const struct layout {
 uint8_t count, parts[4], order[aacchmax];
} layouts[aacchmax + 1] = {
{},
{1, {single}, {0}},
{1, {pair}, {0, 1}},
{2, {single, pair}, {1, 0, 2}},
{3, {single, pair, single}, {2, 0, 1, 3}},
{3, {single, pair, pair}, {1, 0, 2, 3, 4}},
{4, {single, pair, pair, bass}, {1, 0, 2, 3, 4, 5}},
};
typedef struct prefix {
 int16_t next;
 uint8_t bits, total;
} prefix;
typedef struct fft {
 float window[2][1024], pre[2][512], post[2][512], twiddle[2][512];
 uint16_t order[512];
} fft;
static struct {
 prefix huffman[12][256];
 float pow43[2 * pows - 1], gain[256];
 int8_t unpacked[11][289][4];
 fft fft[2];
} tables;
typedef struct bitpos {
 const uint8_t *data;
 size_t size, at;
 bool bad;
} bitpos;
typedef struct shape {
 uint32_t sequence, window, bands, windows, groups, length[8], all, limit;
 const uint16_t *edge;
} shape;
typedef struct tns {
 uint32_t length, order, back;
 float coef[12];
} tns;
typedef struct spikes { uint32_t count, next, at[4], amp[4]; } spikes;
typedef struct chan {
 shape shape;
 uint8_t book[8][64];
 int32_t scale[8][64];
 float coef[1024];
 uint32_t filters[8];
 tns tns[8][3];
} chan;
typedef struct past {
 float overlap[1024];
 uint32_t window;
} past;
static thread_local chan work[aacchmax];
struct aacdecoder {
 uint32_t rate, channels, seed;
 past past[];
};
[[gnu::always_inline]] static inline uint64_t peek(const bitpos *b) {
 const size_t byte = b->at >> 3, size = b->size >> 3;
 if(byte + 8 <= size) return readbe(b->data + byte, 8) << (b->at & 7);
 uint8_t tail[8] = {};
 if(byte < size) memcpy(tail, b->data + byte, size - byte);
 return readbe(tail, 8) << (b->at & 7);
}
static bool skip(bitpos *b, size_t n) {
 b->at += n;
 if(b->at <= b->size) return true;
 b->at = b->size;
 b->bad = true;
 return false;
}
static uint32_t take(bitpos *b, uint32_t n) {
 const uint32_t value = (uint32_t)(peek(b) >> (64 - n));
 return skip(b, n) ? value : 0;
}
static int32_t delta(bitpos *b) {
 const uint64_t bits = peek(b);
 const prefix p = tables.huffman[0][bits >> 56];
 int32_t node = p.next;
 uint32_t n = p.bits;
 while(node >= 0) node = aacsftree[node * 2 + (int32_t)((bits << n++) >> 63)];
 return skip(b, n) ? -node - 61 : 0;
}
static double bessel(double x) {
 double sum = 1, term = 1;
 for(int k = 1; k < 64 && term >= sum * 1e-17; ++k) {
  term *= (x / (2.0 * k)) * (x / (2.0 * k));
  sum += term;
 }
 return sum;
}
static void windows(fft *f, uint32_t size, double alpha) {
 const uint32_t half = size / 2;
 double kaiser[1025], total = 0, sum = 0;
 for(uint32_t i = 0; i <= size; ++i) {
  const double ratio = ((double)i - (double)size / 2) / ((double)size / 2);
  total += kaiser[i] = bessel(M_PI * alpha * sqrt(fmax(0, 1 - ratio * ratio)));
 }
 for(uint32_t i = 0; i < size; ++i) {
  f->window[0][i] = (float)sin(M_PI / (2.0 * size) * ((double)i + 0.5));
  f->window[1][i] = (float)sqrt((sum += kaiser[i]) / total);
 }
 for(uint32_t i = 0; i < half; ++i) {
  const double a = -M_PI * ((double)i + 0.25) / size, b = -M_PI * (double)i / size;
  f->pre[0][i] = (float)cos(a);
  f->pre[1][i] = (float)sin(a);
  f->post[0][i] = (float)cos(b);
  f->post[1][i] = (float)sin(b);
  f->order[i] = (uint16_t)(__builtin_bitreverse32(i) >> (__builtin_clz(half) + 1));
 }
 for(uint32_t step = 1; step < half; step <<= 1)
  for(uint32_t i = 0; i < step; ++i) {
   const double angle = -2 * M_PI * (double)(i * (half / step / 2)) / half;
   f->twiddle[0][step - 1 + i] = (float)cos(angle);
   f->twiddle[1][step - 1 + i] = (float)sin(angle);
  }
}
static void prefixes(prefix *out, const int16_t *tree) {
 for(unsigned i = 0; i < 256; ++i) {
  int16_t node = 0;
  uint8_t bits = 0;
  while(node >= 0 && bits < 8) node = tree[node * 2 + (int32_t)(i >> (7 - bits++) & 1)];
  out[i] = (prefix){node, bits, bits};
 }
}
static void prepare(void) {
 static const uint8_t bases[] = {3, 3, 3, 3, 9, 9, 8, 8, 13, 13, 17};
 prefixes(tables.huffman[0], aacsftree);
 for(int32_t i = 0; i < 256; ++i) tables.gain[i] = exp2f(0.25f * (float)(i - 100));
 for(size_t book = 0; book < _Countof(bases); ++book) {
  const bool plain = book == 2 || book == 3 || book >= 6;
  const int32_t base = bases[book], offset = plain ? 0 : base / 2, count = book < 4 ? 4 : 2;
  prefixes(tables.huffman[book + 1], aactrees[book]);
  for(int32_t symbol = 0; symbol < 289; ++symbol)
   for(int32_t i = count, rest = symbol; i--; rest /= base) tables.unpacked[book][symbol][i] = (int8_t)(rest % base - offset);
  for(size_t i = 0; i < 256 && plain; ++i) {
   prefix *p = &tables.huffman[book + 1][i];
   for(int32_t k = 0; k < count && p->next < 0; ++k) p->total += tables.unpacked[book][-p->next - 1][k] != 0;
  }
 }
 for(int i = 0; i < pows; ++i) {
  tables.pow43[pows - 1 - i] = -(float)pow(i, 4.0 / 3);
  tables.pow43[pows - 1 + i] = (float)pow(i, 4.0 / 3);
 }
 windows(&tables.fft[0], 1024, 4);
 windows(&tables.fft[1], 128, 6);
}
static f8 splat(float v) { return (f8){v, v, v, v, v, v, v, v}; }
static f8 mirror(f8 v) { return __builtin_shufflevector(v, v, 7, 6, 5, 4, 3, 2, 1, 0); }
static void cross(f8 *re, f8 *im, uint32_t a, uint32_t b, f8 wr, f8 wi) {
 const f8 tr = re[b] * wr - im[b] * wi, ti = re[b] * wi + im[b] * wr;
 re[b] = re[a] - tr;
 im[b] = im[a] - ti;
 re[a] += tr;
 im[a] += ti;
}
static void scatter(f8 rows[8], float *to, const uint16_t *order) {
 turn4(rows);
 turn4(rows + 4);
 for(uint32_t i = 0; i < 4; ++i) {
  store8(to + order[i], __builtin_shufflevector(rows[i], rows[i + 4], 0, 1, 2, 3, 8, 9, 10, 11));
  store8(to + order[i + 4], __builtin_shufflevector(rows[i], rows[i + 4], 4, 5, 6, 7, 12, 13, 14, 15));
 }
}
static void overlapadd(float *out, uint32_t at, f8 forward, f8 backward, const float *rise, const float *fall, float *overlap) {
 const f8 lanes[2] = {__builtin_shufflevector(forward, backward, 0, 15, 1, 14, 2, 13, 3, 12), __builtin_shufflevector(forward, backward, 4, 11, 5, 10, 6, 9, 7, 8)};
 for(uint32_t half = 0; half < 2; ++half, at += 8) {
  if(!overlap) store8(out + at, lanes[half]);
  else if(at < 1024) store8(out + at, lanes[half] * load8(rise + at) + load8(overlap + at));
  else store8(overlap + at - 1024, lanes[half] * mirror(load8(fall + 2040 - at)));
 }
}
static void imdct(const float *in, float *out, uint32_t n, const float *rise, const float *fall, float *overlap) {
 static const uint8_t reversed[8] = {0, 4, 2, 6, 1, 5, 3, 7};
 const fft *f = &tables.fft[n != 1024];
 const float *wr = f->twiddle[0], *wi = f->twiddle[1];
 const uint32_t quarter = n / 2, eighth = quarter / 8;
 alignas(32) float re[512], im[512];
 for(uint32_t base = 0; base < eighth; base += 8) {
  f8 a[8], b[8];
  for(uint32_t row = 0; row < 8; ++row) {
   const uint32_t i = reversed[row] * eighth + base;
   const f8 x = __builtin_shufflevector(load8(in + 2 * i), load8(in + 2 * i + 8), 0, 2, 4, 6, 8, 10, 12, 14);
   const f8 y = __builtin_shufflevector(load8(in + n - 16 - 2 * i), load8(in + n - 8 - 2 * i), 15, 13, 11, 9, 7, 5, 3, 1), c = load8(f->pre[0] + i), s = load8(f->pre[1] + i);
   a[row] = x * c - y * s;
   b[row] = x * s + y * c;
  }
  for(uint32_t step = 1; step < 8; step *= 2)
   for(uint32_t row = 0; row < 8; ++row)
    if(!(row & step)) cross(a, b, row, row + step, splat(wr[step - 1 + (row & (step - 1))]), splat(wi[step - 1 + (row & (step - 1))]));
  scatter(a, re, f->order + base);
  scatter(b, im, f->order + base);
 }
 uint32_t half = 8;
 for(; half * 2 < quarter; half *= 4)
  for(uint32_t start = 0; start < quarter; start += half * 4)
   for(uint32_t i = 0; i < half; i += 8) {
    f8 a[4], b[4];
    float *r = re + start + i, *m = im + start + i;
    for(uint32_t lane = 0; lane < 4; ++lane) {
     a[lane] = load8(r + lane * half);
     b[lane] = load8(m + lane * half);
    }
    const f8 c = load8(wr + half - 1 + i), s = load8(wi + half - 1 + i);
    cross(a, b, 0, 1, c, s);
    cross(a, b, 2, 3, c, s);
    cross(a, b, 0, 2, load8(wr + 2 * half - 1 + i), load8(wi + 2 * half - 1 + i));
    cross(a, b, 1, 3, load8(wr + 3 * half - 1 + i), load8(wi + 3 * half - 1 + i));
    for(uint32_t lane = 0; lane < 4; ++lane) {
     store8(r + lane * half, a[lane]);
     store8(m + lane * half, b[lane]);
    }
   }
 for(uint32_t i = 0; i < quarter - half; i += 8) {
  f8 a[2] = {load8(re + i), load8(re + i + half)}, b[2] = {load8(im + i), load8(im + i + half)};
  cross(a, b, 0, 1, load8(wr + half - 1 + i), load8(wi + half - 1 + i));
  store8(re + i, a[0]);
  store8(im + i, b[0]);
  store8(re + i + half, a[1]);
  store8(im + i + half, b[1]);
 }
 for(uint32_t front = 0; front < quarter / 2; front += 8) {
  const uint32_t back = quarter - 8 - front;
  const f8 scale = splat(1 / (32768 * (float)n));
  f8 even[2], odd[2];
  for(uint32_t side = 0; side < 2; ++side) {
   const uint32_t i = side ? back : front;
   const f8 r = load8(re + i), m = load8(im + i), c = load8(f->post[0] + i), s = load8(f->post[1] + i);
   even[side] = (r * c - m * s) * scale;
   odd[side] = -(r * s + m * c) * scale;
  }
  overlapadd(out, 2 * (quarter / 2 - 8 - front), even[1], odd[0], rise, fall, overlap);
  overlapadd(out, quarter + 2 * front, -odd[0], -even[1], rise, fall, overlap);
  overlapadd(out, quarter + 2 * back, -odd[1], -even[0], rise, fall, overlap);
  overlapadd(out, 3 * quarter + 2 * front, -even[0], -odd[1], rise, fall, overlap);
 }
}
static void filterbank(const chan *ch, past *p, float *out) {
 const uint32_t sequence = ch->shape.sequence;
 const float *before = tables.fft[0].window[p->window], *now = tables.fft[0].window[ch->shape.window];
 const float *brief = tables.fft[1].window[p->window], *next = tables.fft[1].window[ch->shape.window];
 float frame[2048];
 p->window = ch->shape.window;
 if(!sequence) {
  imdct(ch->coef, out, 1024, before, now, p->overlap);
  return;
 }
 if(sequence == eight) {
  float part[256];
  memset(frame, 0, sizeof(frame));
  for(uint32_t w = 0; w < 8; ++w) {
   const float *left = w ? next : brief;
   float *to = frame + 448 + w * 128;
   imdct(ch->coef + w * 128, part, 128, nullptr, nullptr, nullptr);
   for(uint32_t i = 0; i < 128; ++i) {
    to[i] += part[i] * left[i];
    to[128 + i] += part[128 + i] * next[127 - i];
   }
  }
 } else {
  imdct(ch->coef, frame, 1024, nullptr, nullptr, nullptr);
  if(sequence == 3) {
   memset(frame, 0, 448 * sizeof(float));
   for(uint32_t i = 0; i < 128; ++i) frame[448 + i] *= brief[i];
   for(uint32_t i = 0; i < 1024; ++i) frame[1024 + i] *= now[1023 - i];
  } else {
   for(uint32_t i = 0; i < 1024; ++i) frame[i] *= before[i];
   for(uint32_t i = 0; i < 128; ++i) frame[1472 + i] *= next[127 - i];
   memset(frame + 1600, 0, 448 * sizeof(float));
  }
 }
 for(uint32_t i = 0; i < 1024; ++i) {
  out[i] = frame[i] + p->overlap[i];
  p->overlap[i] = frame[1024 + i];
 }
}
static bool readshape(bitpos *b, uint32_t rate, shape *s) {
 take(b, 1);
 *s = (shape){.sequence = take(b, 2), .windows = 1, .groups = 1, .length = {1}};
 s->window = take(b, 1);
 if(s->sequence != eight) {
  s->bands = take(b, 6);
  s->all = swbslong[rate];
  s->edge = swblong[rate];
  s->limit = tnslong[rate];
  return !take(b, 1) && !b->bad && s->bands <= s->all;
 }
 s->bands = take(b, 4);
 for(uint32_t left = 7, joined = take(b, 7); left--;) {
  s->groups += !(joined >> left & 1);
  ++s->length[s->groups - 1];
 }
 s->windows = 8;
 s->all = swbsshort[rate];
 s->edge = swbshort[rate];
 s->limit = tnsshort[rate];
 return !b->bad && s->bands <= s->all;
}
static bool readbooks(bitpos *b, chan *ch) {
 const uint32_t width = ch->shape.sequence == eight ? 3 : 5, more = (1U << width) - 1;
 for(uint32_t g = 0; g < ch->shape.groups; ++g)
  for(uint32_t band = 0; band < ch->shape.bands;) {
   const uint32_t book = take(b, 4);
   uint32_t n = 0, part;
   do n += part = take(b, width);
   while(part == more && n < 64);
   if(b->bad || book == 12 || band + n > ch->shape.bands) return false;
   memset(ch->book[g] + band, (int)book, n);
   band += n;
  }
 return true;
}
static bool readscales(bitpos *b, chan *ch, int32_t gain) {
 int32_t hiss = gain - 90, balance = 0;
 bool first = true;
 for(uint32_t g = 0; g < ch->shape.groups; ++g)
  for(uint32_t band = 0; band < ch->shape.bands; ++band) {
   const uint8_t book = ch->book[g][band];
   int32_t *scale = &ch->scale[g][band];
   if(!book) *scale = 0;
   else if(book > noise) *scale = balance += delta(b);
   else if(book < noise) *scale = gain += delta(b);
   else *scale = hiss += first ? (int32_t)take(b, 9) - 256 : delta(b);
   first &= book != noise;
   if(b->bad || gain < 0 || gain > 255) return false;
  }
 return true;
}
static bool readtns(bitpos *b, chan *ch) {
 const bool brief = ch->shape.sequence == eight;
 memset(ch->filters, 0, sizeof(ch->filters));
 if(!take(b, 1)) return true;
 for(uint32_t w = 0; w < ch->shape.windows; ++w) {
  ch->filters[w] = take(b, brief ? 1 : 2);
  if(!ch->filters[w]) continue;
  const uint32_t resolution = take(b, 1) + 3;
  for(tns *t = ch->tns[w]; t < ch->tns[w] + ch->filters[w]; ++t) {
   t->length = take(b, brief ? 4 : 6);
   t->order = take(b, brief ? 3 : 5);
   if(t->order > _Countof(t->coef)) return false;
   if(!t->order) continue;
   t->back = take(b, 1);
   const uint32_t bits = resolution - take(b, 1);
   double lpc[_Countof(t->coef)], old[_Countof(t->coef)];
   for(uint32_t i = 0; i < t->order; ++i) {
    const uint32_t raw = take(b, bits);
    const int32_t value = raw >> (bits - 1) ? (int32_t)raw - (1 << bits) : (int32_t)raw;
    const double k = sin((double)value / (((double)(1 << (resolution - 1)) - (value < 0 ? -0.5 : 0.5)) / (M_PI / 2)));
    memcpy(old, lpc, i * sizeof(*lpc));
    for(uint32_t j = 0; j < i; ++j) lpc[j] = old[j] + k * old[i - 1 - j];
    lpc[i] = k;
   }
   for(uint32_t i = 0; i < t->order; ++i) t->coef[i] = (float)lpc[i];
  }
 }
 return !b->bad;
}
[[gnu::always_inline]] static inline bool readband(bitpos *b, float *to, uint32_t first, uint32_t width, float gain, uint8_t book, spikes *s, uint32_t count, bool plain) {
 const int16_t *tree = aactrees[book - 1];
 const prefix *starts = tables.huffman[book];
 const int8_t (*unpacked)[4] = tables.unpacked[book - 1];
 const bool runs = tree[0] < 0 && !s->count;
 uint64_t bits = peek(b);
 uint32_t used = 0;
 for(uint32_t i = 0; i < width; i += count) {
  if(used > 32) {
   b->at += used;
   bits = peek(b);
   used = 0;
  }
  const uint32_t run = runs ? (uint32_t)__builtin_clzll(bits | 1ULL << 39) : 0;
  if(run > 3) {
   const uint32_t skipped = run < (width - i) / count ? run : (width - i) / count;
   i += (skipped - 1) * count;
   bits <<= skipped;
   used += skipped;
   continue;
  }
  const prefix p = starts[bits >> 56];
  int32_t node = p.next, values[4];
  uint32_t sign = p.bits, total = p.total;
  if(node >= 0) {
   while(node >= 0) node = tree[node * 2 + (int32_t)((bits << sign++) >> 63)];
   total = sign;
   for(uint32_t k = 0; k < count && plain; ++k) total += unpacked[-node - 1][k] != 0;
  }
  for(uint32_t k = 0; k < count; ++k) {
   values[k] = unpacked[-node - 1][k];
   if(!plain) continue;
   const uint32_t some = values[k] != 0;
   const int32_t flip = -(int32_t)((uint32_t)((bits << sign) >> 63) & some);
   values[k] = (values[k] ^ flip) - flip;
   sign += some;
  }
  bits <<= total;
  used += total;
  if(book == 11 && (abs(values[0]) == 16 || abs(values[1]) == 16)) {
   b->at += used;
   for(uint32_t k = 0; k < count; ++k) {
    if(abs(values[k]) != 16) continue;
    const uint64_t escape = peek(b);
    const uint32_t ones = (uint32_t)__builtin_clzll(~escape | 1);
    if(ones > 8) return false;
    const int32_t value = (int32_t)((16U << ones) + (uint32_t)((escape << (ones + 1)) >> (60 - ones)));
    values[k] = values[k] < 0 ? -value : value;
    b->at += 2 * ones + 5;
   }
   bits = peek(b);
   used = 0;
  }
  for(uint32_t k = 0; k < count; ++k) {
   for(; s->next < s->count && s->at[s->next] <= first + i + k; ++s->next)
    if(s->at[s->next] == first + i + k) values[k] += values[k] > 0 ? (int32_t)s->amp[s->next] : -(int32_t)s->amp[s->next];
   to[i + k] = tables.pow43[pows - 1 + values[k]] * gain;
  }
 }
 b->at += used;
 return b->at <= b->size;
}
static bool readcoefs(bitpos *b, chan *ch, spikes *s) {
 memset(ch->coef, 0, sizeof(ch->coef));
 for(uint32_t g = 0, start = 0; g < ch->shape.groups; start += ch->shape.length[g++])
  for(uint32_t band = 0; band < ch->shape.bands; ++band) {
   const uint8_t book = ch->book[g][band];
   if(!book || book >= noise) continue;
   const uint32_t first = ch->shape.edge[band], width = ch->shape.edge[band + 1] - first;
   const float gain = tables.gain[ch->scale[g][band]];
   for(uint32_t w = start; w < start + ch->shape.length[g]; ++w) {
    float *to = ch->coef + w * 128 + first;
    bool ok;
    if(book <= 2) ok = readband(b, to, first, width, gain, book, s, 4, false);
    else if(book <= 4) ok = readband(b, to, first, width, gain, book, s, 4, true);
    else if(book <= 6) ok = readband(b, to, first, width, gain, book, s, 2, false);
    else if(book <= 10) ok = readband(b, to, first, width, gain, book, s, 2, true);
    else ok = readband(b, to, first, width, gain, 11, s, 2, true);
    if(!ok) return false;
   }
  }
 return true;
}
static void addnoise(aacdecoder *d, chan *ch) {
 for(uint32_t g = 0, start = 0; g < ch->shape.groups; start += ch->shape.length[g++])
  for(uint32_t band = 0; band < ch->shape.bands; ++band)
   for(uint32_t w = start; ch->book[g][band] == noise && w < start + ch->shape.length[g]; ++w) {
    const uint32_t first = ch->shape.edge[band], end = ch->shape.edge[band + 1];
    float *coef = ch->coef + w * 128, energy = 0;
    for(uint32_t i = first; i < end; ++i) {
     d->seed = d->seed * 1'664'525 + 1'013'904'223;
     coef[i] = (float)(int32_t)d->seed;
     energy += coef[i] * coef[i];
    }
    const float gain = exp2f(0.25f * (float)ch->scale[g][band]) / sqrtf(energy);
    for(uint32_t i = first; i < end; ++i) coef[i] *= gain;
   }
}
static bool readchannel(aacdecoder *d, bitpos *b, chan *ch, bool shaped) {
 const int32_t gain = (int32_t)take(b, 8);
 spikes s = {};
 if((!shaped && !readshape(b, d->rate, &ch->shape)) || !readbooks(b, ch) || !readscales(b, ch, gain)) return false;
 if(take(b, 1)) {
  s.count = take(b, 2) + 1;
  const uint32_t band = take(b, 6);
  if(ch->shape.sequence == eight || band >= ch->shape.all) return false;
  for(uint32_t i = 0, at = ch->shape.edge[band]; i < s.count; ++i) {
   s.at[i] = at += take(b, 5);
   s.amp[i] = take(b, 4);
  }
 }
 return readtns(b, ch) && !take(b, 1) && !b->bad && readcoefs(b, ch, &s);
}
static void unmix(chan *left, chan *right, uint32_t mode, const uint64_t mid[8]) {
 const shape *s = &right->shape;
 for(uint32_t g = 0, start = 0; g < s->groups; start += s->length[g++])
  for(uint32_t band = 0; band < s->bands; ++band) {
   const uint8_t a = left->book[g][band], b = right->book[g][band];
   const bool used = mid[g] << band >> 63, balance = b > noise, copy = balance || (used && a == noise && b == noise);
   if(!copy && (!used || a >= noise || b >= noise)) continue;
   float scale = copy ? exp2f(0.25f * (float)(balance ? -right->scale[g][band] : right->scale[g][band] - left->scale[g][band])) : 0;
   if(balance && (b == 14) != (mode == 1 && used)) scale = -scale;
   for(uint32_t w = start; w < start + s->length[g]; ++w)
    for(uint32_t i = w * 128 + s->edge[band]; i < w * 128 + s->edge[band + 1]; i += 4) {
     f4 x, y;
     memcpy(&x, left->coef + i, sizeof(x));
     memcpy(&y, right->coef + i, sizeof(y));
     const f4 sum = x + y, out = copy ? x * scale : x - y;
     if(!copy) memcpy(left->coef + i, &sum, sizeof(sum));
     memcpy(right->coef + i, &out, sizeof(out));
    }
  }
}
static bool readpair(aacdecoder *d, bitpos *b, chan *left, chan *right) {
 const bool shared = take(b, 1);
 uint32_t mode = 0;
 uint64_t mid[8] = {};
 if(shared) {
  if(!readshape(b, d->rate, &left->shape)) return false;
  right->shape = left->shape;
  mode = take(b, 2);
  if(mode == 3) return false;
  for(uint32_t g = 0; mode && g < left->shape.groups; ++g) {
   mid[g] = mode == 2 ? UINT64_MAX : peek(b);
   if(mode == 1) skip(b, left->shape.bands);
  }
 }
 if(!readchannel(d, b, left, shared) || !readchannel(d, b, right, shared)) return false;
 addnoise(d, left);
 addnoise(d, right);
 if(shared) unmix(left, right, mode, mid);
 return true;
}
static void filter(chan *ch) {
 const shape *s = &ch->shape;
 const uint32_t limit = s->limit < s->bands ? s->limit : s->bands;
 for(uint32_t w = 0; w < s->windows; ++w) {
  uint32_t top = s->all;
  for(const tns *t = ch->tns[w]; t < ch->tns[w] + ch->filters[w]; ++t) {
   const uint32_t low = top > t->length ? top - t->length : 0, from = s->edge[low < limit ? low : limit], to = s->edge[top < limit ? top : limit];
   const int32_t step = t->back ? -1 : 1;
   float *at = ch->coef + w * 128 + (t->back ? to - 1 : from);
   top = low;
   for(int32_t i = 0; i < (int32_t)(to - from); ++i, at += step)
    for(int32_t k = 1; k <= (i < (int32_t)t->order ? i : (int32_t)t->order); ++k) *at -= t->coef[k - 1] * at[-k * step];
  }
 }
}
aacdecoder *aacnew(uint32_t rateindex, uint32_t channels) {
 static once_flag once = ONCE_FLAG_INIT;
 call_once(&once, prepare);
 aacdecoder *d = calloc(1, sizeof(*d) + channels * sizeof(*d->past));
 if(d) *d = (aacdecoder){.rate = rateindex, .channels = channels, .seed = 0x1f2e3d4c};
 return d;
}
static bool skipconfig(bitpos *b) {
 take(b, 10);
 const uint32_t front = take(b, 4), side = take(b, 4), back = take(b, 4), low = take(b, 2), data = take(b, 3), coupled = take(b, 4);
 for(uint32_t i = 0; i < 3; ++i)
  if(take(b, 1)) take(b, i == 2 ? 3 : 4);
 skip(b, (front + side + back + coupled) * 5 + (low + data) * 4);
 b->at = (b->at + 7) & ~(size_t)7;
 return skip(b, take(b, 8) * 8);
}
bool aacdecode(aacdecoder *d, const uint8_t *data, size_t size, float *pcm) {
 const struct layout *layout = &layouts[d->channels];
 bitpos b = {.data = data, .size = size * 8};
 uint32_t part = 0, slot = 0;
 for(uint32_t id; (id = take(&b, 3)) != last;) {
  bool ok = !b.bad;
  if(id == single || id == bass || id == pair) {
   if(part == layout->count || layout->parts[part++] != id) return false;
   take(&b, 4);
   ok = id == pair ? readpair(d, &b, &work[slot], &work[slot + 1]) : readchannel(d, &b, &work[slot], false);
   if(ok && id != pair) addnoise(d, &work[slot]);
   slot += id == pair ? 2 : 1;
  } else if(id == extra) {
   take(&b, 4);
   const bool align = take(&b, 1);
   uint32_t count = take(&b, 8);
   if(count == 255) count += take(&b, 8);
   if(align) b.at = (b.at + 7) & ~(size_t)7;
   ok = skip(&b, count * 8);
  } else if(id == config) {
   ok = skipconfig(&b);
  } else if(id == filler) {
   uint32_t count = take(&b, 4);
   if(count == 15) count += take(&b, 8) - 1;
   ok = !count || (peek(&b) >> 61 != 6 && skip(&b, count * 8));
  } else {
   return false;
  }
  if(!ok || b.bad) return false;
 }
 if(part != layout->count) return false;
 float frame[2][1024];
 for(uint32_t ch = 0; ch < d->channels; ++ch) {
  filter(&work[ch]);
  filterbank(&work[ch], &d->past[ch], frame[ch & 1]);
  for(uint32_t i = 0; d->channels != 2 && i < aacframe; ++i) pcm[i * d->channels + layout->order[ch]] = frame[ch & 1][i];
 }
 for(uint32_t i = 0; d->channels == 2 && i < aacframe; ++i) {
  pcm[2 * i] = frame[0][i];
  pcm[2 * i + 1] = frame[1][i];
 }
 return true;
}
