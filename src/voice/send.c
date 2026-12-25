// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "link.h"
#include <errno.h>
#include <sys/socket.h>
static atomic_uint_fast64_t totalsent, totallost;
packettotals voicetotals(void) { return (packettotals){atomic_load_explicit(&totalsent, memory_order_relaxed), atomic_load_explicit(&totallost, memory_order_relaxed)}; }
static int64_t phase(int64_t at) { return (at + 9'999'999) / 10'000'000 * 10'000'000; }
static void closegaps(voiceconn *v) {
 stutterlog *all = &v->stutter, *gaps = &v->gaps;
 if(!all->count) *all = *gaps;
 else if(gaps->count) {
  all->count += gaps->count;
  all->end_ms = gaps->end_ms;
  if(gaps->max_ms > all->max_ms) all->max_ms = gaps->max_ms;
 }
 gaps->count = 0;
}
void stutterzero(voiceconn *v) {
 closegaps(v);
 v->mediaat = 0;
}
static void stuttersent(voiceconn *v, int64_t now, int64_t end_ms) {
 const int64_t late = v->mediaat ? (now - v->mediaat - slot_ns) / 1'000'000 : 0;
 stutterlog *gaps = &v->gaps;
 if(late >= 100) {
  if(!gaps->count) *gaps = (stutterlog){.position_ms = v->media_ms};
  if(late > gaps->max_ms) gaps->max_ms = late;
  gaps->end_ms = v->media_ms;
  ++gaps->count;
  v->gapat = now;
 } else if(gaps->count && now - v->gapat >= 2'000'000'000) closegaps(v);
 v->mediaat = now;
 v->media_ms = end_ms;
}
stutterlog stuttered(voiceconn *v) {
 mtx_lock(&v->lock);
 stutterzero(v);
 const stutterlog report = v->stutter;
 v->stutter.count = 0;
 mtx_unlock(&v->lock);
 return report;
}
static bool packet(voiceconn *v, const char *opus, size_t size, int64_t at) {
 uint8_t p[12 + opusmost + 64], nonce[12] = {};
 const int64_t gap = v->rtpclock ? at - v->rtpclock : 0;
 if(gap >= slot_ns * 2) v->timestamp += ((uint32_t)((gap + slot_ns / 2) / slot_ns) - 1) * framesamples;
 v->rtpclock = at;
 p[0] = 0x80;
 p[1] = 0x78;
 writebe16(p + 2, v->sequence++);
 writebe32(p + 4, v->timestamp);
 writebe32(p + 8, v->ssrc);
 v->timestamp += framesamples;
 writebe32(nonce, ++v->nonce);
 size_t n = daveseal(v->dave, (const uint8_t *)opus, size, p + 12);
 n = aeadseal(&v->aead, p + 12, nonce, p + 12, n, p, 12);
 memcpy(p + 12 + n, nonce, 4);
 if(send(v->udp, p, n + 16, 0) >= 0) return true;
 if(errno != EAGAIN && errno != ENOBUFS) v->fault = "udp transport";
 return false;
}
int voiceplay(voiceconn *v, int64_t now) {
 if(!v->ready || v->paused) return 0;
 voiceframe *f = v->first;
 if(f && !v->speaking && !v->awaiting) {
  gwspeak(v, true);
  v->silence = 0;
 }
 if(now < v->nextframe || (v->awaiting && !f)) return 0;
 if(!f && !v->silence) {
  if(!v->speaking || now - v->lastpacket < 250'000'000) return 0;
  v->silence = 5;
 }
 const int64_t at = v->nextframe ? v->nextframe : phase(now), next = at + slot_ns;
 const bool late = next < now - slot_ns;
 const bool sent = !v->awaiting && (f ? packet(v, f->data, f->size, late ? now : at) : packet(v, "\xfc\xff\xfe", 3, now));
 v->slot = v->nextframe = late ? phase(now + slot_ns) : next;
 if(sent) v->lastpacket = now;
 if(!f) {
  v->streak = 0;
  if(sent && !--v->silence) {
   gwspeak(v, false);
   voicecut(&v->spare);
  }
  return 2;
 }
 const size_t left = --v->count;
 v->end_ms = f->end_ms;
 v->first = f->next;
 if(!left) v->last = &v->first;
 f->next = v->spare;
 v->spare = f;
 v->streak = sent && left && now - at < slot_ns ? v->streak + (v->streak < 16) : 0;
 const int tell = !sent || left <= 2 || v->streak < 16 ? 2 : 1;
 if(!sent) {
  if(!v->awaiting) {
   ++v->lost;
   atomic_fetch_add_explicit(&totallost, 1, memory_order_relaxed);
  }
  return tell;
 }
 if(v->end_ms < 0) stutterzero(v);
 else stuttersent(v, now, v->end_ms);
 if(!left) v->nextframe = now + 250'000'000;
 v->silence = 0;
 atomic_fetch_add_explicit(&totalsent, 1, memory_order_relaxed);
 return !v->sent++ || left <= 4 ? tell : 0;
}
int64_t voicedue(const voiceconn *v) {
 if(!v->ready || v->paused) return INT64_MAX;
 if(v->count || (v->silence && !v->awaiting)) return v->nextframe;
 const int64_t quiet = v->lastpacket + 250'000'000;
 return !v->speaking || v->awaiting ? INT64_MAX : quiet > v->nextframe ? quiet : v->nextframe;
}
bool voicepush(voiceconn *v, strview opus, int64_t end_ms) {
 mtx_lock(&v->lock);
 const bool ok = v->ready && !v->paused && (v->count < slots || end_ms < 0);
 bool tell = ok && !v->count;
 if(ok) {
  voiceframe *f = v->spare;
  if(f) v->spare = f->next;
  if(!f || opus.size > f->cap) {
   free(f);
   f = malloc(sizeof(*f) + opus.size);
   f->cap = opus.size;
  }
  f->next = nullptr;
  f->end_ms = end_ms;
  f->size = opus.size;
  memcpy(f->data, opus.data, opus.size);
  *v->last = f;
  v->last = &f->next;
  if(v->nextframe > v->slot) {
   const int64_t now = mono_ns();
   const bool recent = v->slot && v->slot >= now - slot_ns, buffered = !recent && v->count && !v->awaiting;
   const int64_t lead = phase(buffered ? now : now + slot_ns), at = recent && v->slot < lead ? v->slot : lead;
   if(v->nextframe > at) {
    v->nextframe = at;
    tell = true;
   }
  }
  ++v->count;
 }
 mtx_unlock(&v->lock);
 if(tell) voicepoke(v);
 return ok;
}
size_t voicecut(voiceframe **at) {
 size_t n = 0;
 for(voiceframe *f; (f = *at); ++n) {
  *at = f->next;
  free(f);
 }
 return n;
}
void voiceclear(voiceconn *v) {
 mtx_lock(&v->lock);
 voiceframe **at = &v->first;
 while(*at && (*at)->end_ms < 0) at = &(*at)->next;
 v->count -= voicecut(at);
 v->last = at;
 v->streak = 0;
 v->end_ms = -1;
 mtx_unlock(&v->lock);
}
int voicetail(voiceconn *v) {
 mtx_lock(&v->lock);
 const int tail = !v->ready || !v->first ? 0 : v->first->end_ms < 0 ? 1 : v->end_ms < 0 ? 0 : 2;
 if(tail > 1) {
  v->end_ms = -1;
  for(voiceframe *f = v->first; f; f = f->next) f->end_ms = -1;
 }
 mtx_unlock(&v->lock);
 return tail;
}
