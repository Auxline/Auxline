// SPDX-License-Identifier: Apache-2.0
#include "voice/voice.h"
static constexpr i64 slotns= 20'000'000;
static au64 totalsent, totallost;
pkttotals vtotals(void) { return (pkttotals){aload(&totalsent, relaxed), aload(&totallost, relaxed)}; }
static void closegaps(vconn *v) {
 stutlog *all= &v->stutter, *gaps= &v->gaps;
 if(!all->count) *all= *gaps;
 else if(gaps->count) {
  all->count+= gaps->count;
  all->endms= gaps->endms;
  if(gaps->maxms > all->maxms) all->maxms= gaps->maxms;
 }
 gaps->count= 0;
}
void stutzero(vconn *v) {
 closegaps(v);
 v->mediaat= 0;
}
static void stutsent(vconn *v, i64 now, i64 endms) {
 const i64 late= v->mediaat ? (now - v->mediaat - slotns) / 1'000'000 : 0;
 stutlog *gaps= &v->gaps;
 if(late >= 100) {
  if(!gaps->count) *gaps= (stutlog){.posms= v->mediams};
  if(late > gaps->maxms) gaps->maxms= late;
  gaps->endms= v->mediams;
  ++gaps->count;
  v->gapat= now;
 } else if(gaps->count && now - v->gapat >= 2'000'000'000) closegaps(v);
 v->mediaat= now;
 v->mediams= endms;
}
stutlog stuttered(vconn *v) {
 mlock(&v->lock);
 stutzero(v);
 const stutlog report= v->stutter;
 v->stutter.count= 0;
 munlock(&v->lock);
 return report;
}
void vflush(vline *l) {
 vbatch *b= l->batch;
 for(unsigned at= 0; at < l->held;) {
  const int n= sendmmsg(l->udp, b->all + at, l->held - at, 0);
  if(n > 0) {
   at+= (unsigned)n;
   continue;
  }
  vconn *v= b->who[at++];
  v->fault= "udp transport";
  mlock(&v->lock);
  ++v->lost;
  munlock(&v->lock);
  aadd(&totallost, 1, relaxed);
 }
 l->held= 0;
}
static void packet(vconn *v, const char *opus, uz size, i64 at) {
 vline *l= v->line;
 if(l->held == 64) vflush(l);
 vbatch *b= l->batch;
 const unsigned i= l->held++;
 u8 *p= i ? (u8 *)b->parts[i - 1].base + b->parts[i - 1].len : b->data[0], nonce[12]= {};
 const i64 gap= v->rtpclock ? at - v->rtpclock : 0;
 if(gap >= slotns * 2) v->timestamp+= ((u32)((gap + slotns / 2) / slotns) - 1) * framelen;
 v->rtpclock= at;
 p[0]= 0x80;
 p[1]= 0x78;
 writebe16(p + 2, v->sequence++);
 writebe32(p + 4, v->timestamp);
 writebe32(p + 8, v->ssrc);
 v->timestamp+= framelen;
 writebe32(nonce, ++v->nonce);
 uz n= daveseal(v->dave, (const u8 *)opus, size, p + 12);
 n= aeadseal(&v->aead, p + 12, nonce, p + 12, n, p, 12);
 memcpy(p + 12 + n, nonce, 4);
 b->who[i]= v;
 b->parts[i]= (struct iovec){p, n + 16};
 b->all[i].hdr= (struct msghdr){.name= &v->to, .namelen= sizeof(v->to), .iov= &b->parts[i], .iovlen= 1};
}
int vplay(vconn *v, i64 now) {
 if(!v->ready || v->paused) return 0;
 vframe *f= v->first;
 if(f && !v->speaking && !v->awaiting) {
  gwspeak(v, true);
  v->silence= 0;
 }
 if(now < v->nextframe || (v->awaiting && !f)) return 0;
 if(!f && !v->silence) {
  if(!v->speaking || now - v->lastpkt < 250'000'000) return 0;
  v->silence= 5;
 }
 const i64 lag= now - v->nextframe, at= lag > slotns * 2 ? now : v->nextframe;
 const bool sent= !v->awaiting;
 if(sent) packet(v, f ? f->data : "\xfc\xff\xfe", f ? f->size : 3, f ? at : now);
 v->slot= v->nextframe= at - at % slotns + slotns;
 if(sent) v->lastpkt= now;
 if(!f) {
  v->slot= v->streak= 0;
  if(!--v->silence) {
   gwspeak(v, false);
   vcut(&v->spare);
  }
  return 2;
 }
 const uz left= --v->count;
 v->endms= f->endms;
 v->first= f->next;
 if(!left) v->last= &v->first;
 f->next= v->spare;
 v->spare= f;
 v->streak= sent && left && lag < slotns ? v->streak + (v->streak < 16) : 0;
 if(!sent) return 2;
 const int tell= left <= 2 || v->streak < 16 ? 2 : 1;
 if(v->endms < 0) stutzero(v);
 else stutsent(v, now, v->endms);
 if(!left) v->nextframe= now + 250'000'000;
 v->silence= 0;
 aadd(&totalsent, 1, relaxed);
 return !v->sent++ || left <= 4 ? tell : 0;
}
i64 vdue(const vconn *v) {
 if(!v->ready || v->paused) return i64max;
 if(v->count || (v->silence && !v->awaiting)) return v->nextframe;
 const i64 quiet= v->lastpkt + 250'000'000;
 return !v->speaking || v->awaiting ? i64max : quiet > v->nextframe ? quiet : v->nextframe;
}
void vpush(vconn *v, strview opus, i64 endms) {
 const uz size= sizeof(vframe) + opus.size;
 vframe *f= v->stock;
 if(f && (v->stock= f->next)) warm(v->stock, size);
 if(!f || opus.size > f->cap) {
  free(f);
  f= malloc(size);
  f->cap= opus.size;
 }
 f->next= nullptr;
 f->endms= endms;
 f->size= opus.size;
 memcpy(f->data, opus.data, opus.size);
 mlock(&v->lock);
 bool tell= !v->count++;
 *v->last= f;
 v->last= &f->next;
 if(v->nextframe > v->slot) {
  const i64 now= monons();
  const bool recent= v->slot && v->slot >= now - slotns;
  const i64 lead= !recent && v->count > 1 && !v->awaiting ? now : now + slotns, at= recent && v->slot < lead ? v->slot : lead;
  if(v->nextframe > at) {
   v->nextframe= at;
   tell= true;
  }
 }
 munlock(&v->lock);
 if(tell) vpoke(v);
}
uz vcut(vframe **at) {
 uz n= 0;
 for(vframe *f; (f= *at); ++n) {
  *at= f->next;
  free(f);
 }
 return n;
}
void vclear(vconn *v) {
 vcut(&v->stock);
 mlock(&v->lock);
 vframe **at= &v->first;
 while(*at && (*at)->endms < 0) at= &(*at)->next;
 v->count-= vcut(at);
 v->last= at;
 v->streak= 0;
 v->endms= -1;
 munlock(&v->lock);
}
int vtail(vconn *v) {
 mlock(&v->lock);
 const int tail= !v->ready || !v->first ? 0 : v->first->endms < 0 ? 1 : v->endms < 0 ? 0 : 2;
 if(tail > 1) {
  v->endms= -1;
  for(vframe *f= v->first; f; f= f->next) f->endms= -1;
 }
 munlock(&v->lock);
 return tail;
}
