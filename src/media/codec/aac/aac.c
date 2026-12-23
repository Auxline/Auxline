// SPDX-License-Identifier: Apache-2.0
#include "../layout.h"
#include "../feed.h"
#include "bytes.h"
#include "grow.h"
#include "lc.h"
#include <string.h>
typedef struct unit { uint64_t offset : 40, size : 24; } unit;
typedef struct aac {
 pcmfeed pcm;
 mediain *io;
 mediastatus fail;
 uint32_t rateindex, channels;
 uint64_t lead, frame, base, *ends, *offsets;
 size_t count, loaded, unitcount, unitcap, size, cap;
 unit *units;
 const uint8_t *data;
 uint8_t *buf;
 aacdecoder *decoder;
} aac;
static bool fail(aac *a, mediastatus why) {
 if(a->fail == mediaok) a->fail = why;
 return false;
}
static const uint8_t *peek(aac *a, uint64_t at, size_t n) {
 if(a->data) {
  if(at <= a->size && n <= a->size - at) return a->data + at;
  fail(a, badmedia);
  return nullptr;
 }
 if(n > 1 << 20) {
  fail(a, nosource);
  return nullptr;
 }
 if(n > a->cap) {
  uint8_t *buf = growarray(a->buf, &a->cap, n, 1024, 1);
  if(!buf) {
   fail(a, nomemory);
   return nullptr;
  }
  a->buf = buf;
 }
 mediastatus status = ioseek(a->io, at);
 if(status == mediaok) status = ioexact(a->io, a->buf, n);
 if(status == mediaok) return a->buf;
 fail(a, status);
 return nullptr;
}
static strview cut(strview s, size_t n) { return n < s.size ? (strview){s.data + n, s.size - n} : (strview){}; }
static uint32_t word(strview s, size_t at) { return at + 4 <= s.size ? readbe32((const uint8_t *)s.data + at) : 0; }
static strview box(strview in, const char *type) {
 while(in.size >= 8) {
  const uint32_t size = word(in, 0);
  if(size < 8 || size > in.size) break;
  if(!memcmp(in.data + 4, type, 4)) return (strview){in.data + 8, size - 8};
  in = cut(in, size);
 }
 return (strview){};
}
static strview tagged(strview s, char tag) {
 size_t size = 0;
 if(!s.size || *s.data != tag) return (strview){};
 do {
  s = cut(s, 1);
  if(!s.size) return s;
  size = size << 7 | (*s.data & 127);
 } while(*s.data & 128);
 s = cut(s, 1);
 return (strview){s.data, size < s.size ? size : s.size};
}
static bool find(aac *a, uint64_t *at, uint64_t end, const char *type, uint32_t *size) {
 while(*at + 8 <= end) {
  const uint8_t *head = peek(a, *at, 8);
  if(!head) return false;
  const uint32_t whole = readbe32(head);
  if(whole < 8 || whole > end - *at) break;
  const bool hit = !memcmp(head + 4, type, 4);
  *size = whole - 8;
  *at += hit ? 8 : whole;
  if(hit) return true;
 }
 return fail(a, nosource);
}
static bool push(aac *a, uint64_t offset, uint32_t size) {
 if(a->unitcount == a->unitcap) {
  unit *units = growarray(a->units, &a->unitcap, a->unitcount + 1, 256, sizeof(*units));
  if(!units) return fail(a, nomemory);
  a->units = units;
 }
 a->units[a->unitcount++] = (unit){offset, size};
 return true;
}
static bool openmoov(aac *a, uint64_t *at, uint64_t end) {
 uint32_t size;
 const uint8_t *body = find(a, at, end, "moov", &size) ? peek(a, *at, size) : nullptr;
 if(!body) return false;
 const strview trak = box((strview){(const char *)body, size}, "trak"), stbl = box(box(box(trak, "mdia"), "minf"), "stbl"), elst = box(box(trak, "edts"), "elst");
 const strview esds = box(cut(box(cut(box(stbl, "stsd"), 8), "mp4a"), 28), "esds"), config = tagged(cut(tagged(cut(tagged(cut(esds, 4), 3), 3), 4), 13), 5);
 const unsigned bits = config.size >= 2 ? readbe16((const uint8_t *)config.data) : 0;
 if(elst.size >= 20) a->lead = *elst.data ? word(elst, 20) : word(elst, 12);
 a->rateindex = bits >> 7 & 15;
 a->channels = bits >> 3 & 15;
 *at += size;
 return (bits >> 11 == 2 && !(bits & 7) && a->rateindex < _Countof(aacrates) && a->channels && a->channels <= aacchmax) || fail(a, nosource);
}
static bool reserve(aac *a, size_t count) {
 a->count = count;
 a->loaded = SIZE_MAX;
 a->ends = malloc((2 * count + 1) * sizeof(*a->ends));
 a->offsets = a->ends ? a->ends + count : nullptr;
 return a->ends || fail(a, nomemory);
}
static void opendash(aac *a, uint64_t end) {
 uint64_t at = 0;
 uint32_t size;
 const uint8_t *body = openmoov(a, &at, end) && find(a, &at, end, "sidx", &size) ? peek(a, at, size) : nullptr;
 if(!body) return;
 strview s = {(const char *)body, size};
 const uint32_t gap = *body ? word(s, 24) : word(s, 16), count = word(s, *body ? 28 : 20) & 0xffff;
 if(!count || word(s, 8) != aacrates[a->rateindex]) {
  fail(a, nosource);
  return;
 }
 if(!reserve(a, count)) return;
 s = cut(s, *body ? 32 : 24);
 *a->offsets = at + size + gap;
 for(size_t i = 0; i < count; ++i, s = cut(s, 12)) {
  a->ends[i] = (i ? a->ends[i - 1] : a->lead) + word(s, 4);
  a->offsets[i + 1] = a->offsets[i] + word(s, 0);
 }
}
static void openhls(aac *a) {
 const uint64_t *ends;
 uint64_t at = 0;
 size_t count;
 a->fail = a->io->ops->segments(a->io, &ends, &count);
 if(a->fail == mediaok) a->fail = a->io->ops->segment(a->io, SIZE_MAX, &a->data, &a->size);
 if(a->fail != mediaok || !openmoov(a, &at, a->size) || !reserve(a, count)) return;
 for(size_t i = 0; i < count; ++i) {
  const uint64_t samples = (ends[i] * aacrates[a->rateindex] + 500'000) / 1'000'000;
  a->ends[i] = i + 1 < count ? (samples + aacframe / 2) / aacframe * aacframe : samples;
 }
}
static void openadts(aac *a, uint64_t end) {
 for(uint64_t at = 0; end - at >= 7;) {
  const uint8_t *h = peek(a, at, 7);
  if(!h) return;
  const uint32_t head = h[1] & 1 ? 7 : 9, size = (h[3] & 3U) << 11 | (uint32_t)h[4] << 3 | h[5] >> 5, rate = h[2] >> 2 & 15, channels = (h[2] & 1U) << 2 | h[3] >> 6;
  if((readbe16(h) & 0xfff6) != 0xfff0 || size <= head || size > end - at) break;
  if(!at) {
   a->rateindex = rate;
   a->channels = channels;
  }
  if(h[2] >> 6 != 1 || rate >= _Countof(aacrates) || rate != a->rateindex || !channels || channels > aacchmax || channels != a->channels) {
   fail(a, nosource);
   return;
  }
  if(!push(a, at + head, size - head)) return;
  at += size;
 }
 if(!a->unitcount || !reserve(a, 1)) return;
 *a->ends = a->unitcount * aacframe;
 a->loaded = 0;
}
static bool load(aac *a, size_t segment) {
 uint64_t at = 0;
 uint32_t size;
 a->loaded = SIZE_MAX;
 a->unitcount = 0;
 if(a->io->ops->segments) {
  a->data = nullptr;
  a->fail = a->io->ops->segment(a->io, segment, &a->data, &a->size);
  if(a->fail != mediaok) return false;
 } else {
  at = a->offsets[segment];
 }
 const uint8_t *body = find(a, &at, a->size, "moof", &size) ? peek(a, at, size) : nullptr;
 if(!body) return false;
 const strview trun = box(box((strview){(const char *)body, size}, "traf"), "trun");
 const uint32_t flags = word(trun, 0), count = word(trun, 4), stride = 4U * (uint32_t)__builtin_popcount(flags & 0xf00);
 strview rows = cut(trun, 8U + (flags & 1 ? 4 : 0) + (flags & 4 ? 4 : 0));
 if(!(flags & 0x200)) return fail(a, nosource);
 uint64_t offset = 0;
 for(uint32_t i = 0; i < count && rows.size >= stride; ++i, rows = cut(rows, stride)) {
  const uint32_t bytes = word(rows, flags & 0x100 ? 4 : 0);
  if(!push(a, offset, bytes)) return false;
  offset += bytes;
 }
 at += size;
 if(!find(a, &at, a->size, "mdat", &size)) return false;
 a->base = at;
 a->loaded = segment;
 return true;
}
static mediastatus aacmore(void *state, float *out, int64_t *at, size_t *frames) {
 aac *a = state;
 const uint64_t sample = a->frame * aacframe;
 size_t k = a->loaded < a->count && a->loaded && sample >= a->ends[a->loaded - 1] ? a->loaded : 0;
 while(k < a->count && sample >= a->ends[k]) ++k;
 if(k == a->count) return mediaeof;
 if(k != a->loaded && !load(a, k)) return a->fail;
 const size_t i = (sample - (k ? a->ends[k - 1] : 0)) / aacframe;
 if(i >= a->unitcount) return badmedia;
 const uint8_t *payload = peek(a, a->base + a->units[i].offset, a->units[i].size);
 if(!payload) return a->fail;
 if(!a->decoder) a->decoder = aacnew(a->rateindex, a->channels);
 if(!a->decoder) return nomemory;
 if(!aacdecode(a->decoder, payload, a->units[i].size, out)) return baddecode;
 if(a->channels > 2) downmix(out, aacframe, a->channels, true);
 if(a->io->ops->segments && k + 1 < a->count && a->ends[k] - sample <= UINT64_C(3) * a->pcm.rate) a->io->ops->prefetch(a->io, k + 1);
 *at = (int64_t)(a->frame++ * aacframe) - (int64_t)a->lead;
 *frames = aacframe;
 return mediaok;
}
static mediastatus aacjump(void *state, uint64_t sample) {
 aac *a = state;
 const uint64_t frame = (a->lead + sample) / aacframe;
 a->frame = frame > 4 ? frame - 4 : 0;
 a->fail = mediaok;
 free(a->decoder);
 a->decoder = nullptr;
 return mediaok;
}
static mediastatus aacopen(void *state, const demuxin *source, mediainfo *info) {
 aac *a = state;
 a->io = source->io;
 a->size = source->size;
 const uint8_t *head = a->io->ops->segments ? nullptr : peek(a, 0, 1);
 if(a->io->ops->segments) openhls(a);
 else if(head) *head == 0xff ? openadts(a, source->size) : opendash(a, source->size);
 if(a->fail != mediaok) return a->fail;
 if(!a->count || a->ends[a->count - 1] <= a->lead) return nosource;
 a->pcm = (pcmfeed){.rate = aacrates[a->rateindex], .channels = a->channels > 2 ? 2 : a->channels, .most = (size_t)aacframe * a->channels, .jump = aacjump, .more = aacmore};
 return pcmopen(&a->pcm, a->ends[a->count - 1] - a->lead, info);
}
static void aacclose(void *state) {
 aac *a = state;
 free(a->pcm.cache);
 free(a->decoder);
 free(a->ends);
 free(a->units);
 free(a->buf);
}
const demuxops aacops = {sizeof(aac), aacopen, aacclose, pcmseek, pcmnext};
