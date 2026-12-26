// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "link.h"
#include <sys/socket.h>
static atomic_uint_fast64_t totalsent, totallost;
pkttotals vtotals(void) { return (pkttotals){atomic_load_explicit(&totalsent, memory_order_relaxed), atomic_load_explicit(&totallost, memory_order_relaxed)}; }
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
static void stutsent(vconn *v, int64_t now, int64_t endms) {
 const int64_t late= v->mediaat ? (now - v->mediaat - slotns) / 1'000'000 : 0;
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
 mtx_lock(&v->lock);
 stutzero(v);
 const stutlog report= v->stutter;
 v->stutter.count= 0;
 mtx_unlock(&v->lock);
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
  mtx_lock(&v->lock);
  ++v->lost;
  mtx_unlock(&v->lock);
  atomic_fetch_add_explicit(&totallost, 1, memory_order_relaxed);
 }
 l->held= 0;
}
static void packet(vconn *v, const char *opus, size_t size, int64_t at) {
 vline *l= v->line;
 if(l->held == 64) vflush(l);
 vbatch *b= l->batch;
 const unsigned i= l->held++;
 uint8_t *p= i ? (uint8_t *)b->parts[i - 1].iov_base + b->parts[i - 1].iov_len : b->data[0], nonce[12]= {};
 const int64_t gap= v->rtpclock ? at - v->rtpclock : 0;
 if(gap >= slotns * 2) v->timestamp+= ((uint32_t)((gap + slotns / 2) / slotns) - 1) * framelen;
 v->rtpclock= at;
 p[0]= 0x80;
 p[1]= 0x78;
 writebe16(p + 2, v->sequence++);
 writebe32(p + 4, v->timestamp);
 writebe32(p + 8, v->ssrc);
 v->timestamp+= framelen;
 writebe32(nonce, ++v->nonce);
 size_t n= daveseal(v->dave, (const uint8_t *)opus, size, p + 12);
 n= aeadseal(&v->aead, p + 12, nonce, p + 12, n, p, 12);
 memcpy(p + 12 + n, nonce, 4);
 b->who[i]= v;
 b->parts[i]= (struct iovec){p, n + 16};
 b->all[i].msg_hdr= (struct msghdr){.msg_name= &v->to, .msg_namelen= sizeof(v->to), .msg_iov= &b->parts[i], .msg_iovlen= 1};
}
int vplay(vconn *v, int64_t now) {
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
 const int64_t lag= now - v->nextframe, at= lag > slotns * 2 ? now : v->nextframe;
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
 const size_t left= --v->count;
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
 atomic_fetch_add_explicit(&totalsent, 1, memory_order_relaxed);
 return !v->sent++ || left <= 4 ? tell : 0;
}
int64_t vdue(const vconn *v) {
 if(!v->ready || v->paused) return INT64_MAX;
 if(v->count || (v->silence && !v->awaiting)) return v->nextframe;
 const int64_t quiet= v->lastpkt + 250'000'000;
 return !v->speaking || v->awaiting ? INT64_MAX : quiet > v->nextframe ? quiet : v->nextframe;
}
void vpush(vconn *v, strview opus, int64_t endms) {
 const size_t size= sizeof(vframe) + opus.size;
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
 mtx_lock(&v->lock);
 bool tell= !v->count++;
 *v->last= f;
 v->last= &f->next;
 if(v->nextframe > v->slot) {
  const int64_t now= monons();
  const bool recent= v->slot && v->slot >= now - slotns;
  const int64_t lead= !recent && v->count > 1 && !v->awaiting ? now : now + slotns, at= recent && v->slot < lead ? v->slot : lead;
  if(v->nextframe > at) {
   v->nextframe= at;
   tell= true;
  }
 }
 mtx_unlock(&v->lock);
 if(tell) vpoke(v);
}
size_t vcut(vframe **at) {
 size_t n= 0;
 for(vframe *f; (f= *at); ++n) {
  *at= f->next;
  free(f);
 }
 return n;
}
void vclear(vconn *v) {
 vcut(&v->stock);
 mtx_lock(&v->lock);
 vframe **at= &v->first;
 while(*at && (*at)->endms < 0) at= &(*at)->next;
 v->count-= vcut(at);
 v->last= at;
 v->streak= 0;
 v->endms= -1;
 mtx_unlock(&v->lock);
}
int vtail(vconn *v) {
 mtx_lock(&v->lock);
 const int tail= !v->ready || !v->first ? 0 : v->first->endms < 0 ? 1 : v->endms < 0 ? 0 : 2;
 if(tail > 1) {
  v->endms= -1;
  for(vframe *f= v->first; f; f= f->next) f->endms= -1;
 }
 mtx_unlock(&v->lock);
 return tail;
}
