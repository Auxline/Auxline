// SPDX-License-Identifier: Apache-2.0
#include "../feed.h"
#include "bytes.h"
#include "grow.h"
#include "layer3.h"
#include <string.h>
static constexpr uint64_t stride = 16;
typedef struct mp3 {
 pcmfeed pcm;
 mediain *io;
 uint64_t size, lead, frame, walked, walkat, begin, *index;
 size_t count, cap, have, used;
 uint32_t step, kbps;
 bool ended, eof;
 mp3layer layer3;
 uint8_t first[4], input[16384];
} mp3;
static mediastatus fill(mp3 *m, size_t wanted) {
 if(m->have - m->used >= wanted) return mediaok;
 memmove(m->input, m->input + m->used, m->have - m->used);
 m->have -= m->used;
 m->used = 0;
 while(m->have < wanted && !m->eof) {
  size_t n = 0;
  const mediastatus status = m->io->ops->read(m->io, m->input + m->have, sizeof(m->input) - m->have, &n);
  if(status == mediaeof) m->eof = true;
  else if(status != mediaok) return status;
  m->have += n;
 }
 return mediaok;
}
static mediastatus go(mp3 *m, uint64_t at) {
 m->have = m->used = 0;
 m->eof = false;
 return ioseek(m->io, at);
}
static mediastatus note(mp3 *m, uint32_t bytes) {
 if(m->walked++ % stride == 0) {
  if(m->count == m->cap) {
   uint64_t *index = growarray(m->index, &m->cap, m->count + 1, 256, sizeof(*index));
   if(!index) return nomemory;
   m->index = index;
  }
  m->index[m->count++] = m->walkat;
 }
 m->walkat += bytes;
 return mediaok;
}
static mediastatus walk(mp3 *m, uint64_t target) {
 mediastatus status = mediaok;
 if(m->walked <= target && !m->ended) status = go(m, m->walkat);
 while(status == mediaok && m->walked <= target && !m->ended) {
  l3head h;
  status = fill(m, 4);
  if(status != mediaok) break;
  const uint8_t *p = m->input + m->used;
  m->ended = m->have - m->used < 4 || !l3parse(p, &h) || !headsmatch(m->first, p) || h.framebytes > m->size - m->walkat;
  if(m->ended) break;
  status = note(m, h.framebytes);
  if(m->used + h.framebytes <= m->have) m->used += h.framebytes;
  else if(status == mediaok) status = go(m, m->walkat);
 }
 return status;
}
static mediastatus mp3jump(void *state, uint64_t sample) {
 mp3 *m = state;
 const uint64_t target = (m->lead + sample) / m->step, frame = target > 8 ? target - 8 : 0;
 const uint64_t near = m->begin + frame * m->step * m->kbps * 125 / m->pcm.rate - 1;
 if(m->kbps && frame > m->walked && near < m->size) {
  m->frame = frame;
  l3init(&m->layer3);
  return go(m, near);
 }
 mediastatus status = walk(m, frame);
 if(status != mediaok) return status;
 if(frame >= m->walked) return mediaeof;
 uint64_t at = m->index[frame / stride];
 for(uint64_t i = frame / stride * stride; i < frame; ++i) {
  uint8_t head[4];
  l3head h;
  status = ioseek(m->io, at);
  if(status == mediaok) status = ioexact(m->io, head, sizeof(head));
  if(status != mediaok) return status;
  if(!l3parse(head, &h)) return badmedia;
  at += h.framebytes;
 }
 m->frame = frame;
 l3init(&m->layer3);
 return go(m, at);
}
static mediastatus mp3more(void *state, float *out, int64_t *at, size_t *frames) {
 mp3 *m = state;
 for(int tries = 0; tries < 64; ++tries) {
  mediastatus status = fill(m, 4096);
  if(status != mediaok) return status;
  const size_t left = m->have - m->used;
  if(!left) return mediaeof;
  l3frame info = {};
  const int got = l3decode(&m->layer3, m->input + m->used, (int)left, out, &info);
  m->used += (size_t)info.framebytes;
  if(!info.hz) continue;
  if((uint32_t)info.hz != m->pcm.rate || (uint32_t)info.channels != m->pcm.channels) return nosource;
  if(!got) memset(out, 0, m->step * m->pcm.channels * sizeof(float));
  if(m->size && m->frame == m->walked) {
   m->walkat = m->io->position - left;
   status = note(m, (uint32_t)info.framebytes);
  }
  *at = (int64_t)(m->frame++ * m->step) - (int64_t)m->lead;
  *frames = m->step;
  return status;
 }
 return badmedia;
}
static bool readtag(const uint8_t *p, size_t n, const l3head *h, uint64_t *frames, uint64_t *delay, uint64_t *trim) {
 size_t at = 4U + (h->crc ? 2 : 0) + h->sidebytes;
 *delay = 0;
 *trim = 529;
 if(n >= 54 && !memcmp(p + 36, "VBRI", 4)) {
  *frames = readbe32(p + 50);
  return true;
 }
 if(n < at + 144 || (memcmp(p + at, "Xing", 4) && memcmp(p + at, "Info", 4))) return false;
 const uint32_t flags = readbe32(p + at + 4);
 at += 8;
 if(flags & 1) *frames = readbe32(p + at);
 at += (flags & 1 ? 4 : 0) + (flags & 2 ? 4 : 0) + (flags & 4 ? 100 : 0) + (flags & 8 ? 4 : 0);
 if(!memcmp(p + at, "LAME", 4) || !memcmp(p + at, "Lavc", 4)) {
  const uint32_t gapless = readbe32(p + at + 20) & 0xffffff;
  *delay = gapless >> 12;
  *trim = *delay + (gapless & 0xfff);
 }
 return true;
}
static mediastatus mp3open(void *state, const demuxin *source, mediainfo *info) {
 mp3 *m = state;
 m->io = source->io;
 m->size = source->size;
 mediastatus status = fill(m, 10);
 const uint8_t *p = m->input;
 uint64_t tag = !memcmp(p, "ID3", 3) ? 10 + ((p[6] & 127U) << 21 | (p[7] & 127U) << 14 | (p[8] & 127U) << 7 | (p[9] & 127U)) + (p[5] & 16 ? 10 : 0) : 0;
 if(status == mediaok && tag && m->size) {
  status = go(m, tag);
  tag = 0;
 }
 while(status == mediaok && tag) {
  const size_t n = tag < m->have - m->used ? (size_t)tag : m->have - m->used;
  m->used += n;
  tag -= n;
  if(!n) return nosource;
  status = fill(m, 1);
 }
 l3head h;
 const uint8_t *frame = nullptr;
 for(size_t wanted = 4096; status == mediaok && !frame && wanted <= sizeof(m->input); wanted *= 4) {
  status = fill(m, wanted);
  if(status == mediaok) frame = l3find(m->input + m->used, (int)(m->have - m->used), &h);
 }
 if(status != mediaok) return status;
 if(!frame) return nosource;
 memcpy(m->first, frame, sizeof(m->first));
 m->used = (size_t)(frame - m->input);
 m->step = h.samples;
 m->pcm = (pcmfeed){.rate = h.samplerate, .channels = h.channels, .most = 1152 * 2, .jump = mp3jump, .more = mp3more};
 l3init(&m->layer3);
 if(!m->size) return pcmlive(&m->pcm, info);
 uint64_t frames = 0, delay = 0, trim = 0;
 m->walkat = m->io->position - (m->have - m->used);
 if(readtag(frame, m->have - m->used, &h, &frames, &delay, &trim)) {
  m->used += h.framebytes;
  m->walkat += h.framebytes;
  m->lead = 529 + delay;
 } else {
  trim = 0;
 }
 m->begin = m->walkat;
 if(!frames || !memcmp(frame + 4 + (h.crc ? 2 : 0) + h.sidebytes, "Info", 4)) m->kbps = ((h.framebytes - (frame[2] >> 1 & 1)) * 8 * h.samplerate / h.samples + 999) / 1000;
 if(!frames && source->want_ms > 0) {
  const int64_t ms = (int64_t)((m->size - m->walkat) / (h.framebytes + 1) * m->step * 1000 / h.samplerate);
  info->duration_ms = ms < source->want_ms ? ms : source->want_ms;
  return pcmlive(&m->pcm, info);
 }
 if(!frames) {
  const uint64_t begin = m->walkat;
  status = walk(m, UINT64_MAX - 1);
  if(status == mediaok) status = go(m, begin);
  if(status != mediaok) return status;
  frames = m->walked;
 }
 if(frames * m->step <= trim) return nosource;
 return pcmopen(&m->pcm, frames * m->step - trim, info);
}
static void mp3close(void *state) {
 mp3 *m = state;
 free(m->pcm.cache);
 free(m->index);
}
const demuxops mp3ops = {sizeof(mp3), mp3open, mp3close, pcmseek, pcmnext};
