// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "grow.h"
#include "link.h"
#include "../protocol/writer.h"
#include <sched.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
static mtx_t lock;
static vline lines[1024];
void vwatch(int fd, uint32_t events, vconn *v) { epoll_ctl(v->line->poller, events ? EPOLL_CTL_ADD : EPOLL_CTL_DEL, fd, &(struct epoll_event){.events= events, .data.ptr= v}); }
static void fail(vconn *v, int64_t now) {
 v->why= v->fault;
 v->fault= nullptr;
 gwclose(v);
 uint32_t jitter;
 randbytes((uint8_t *)&jitter, sizeof(jitter));
 const uint32_t most= ((const uint8_t[]){0, 3, 6, 12, 30})[v->attempts];
 if(v->attempts < 4) ++v->attempts;
 if(!v->dead) v->nexttry= now + (most - jitter % (most / 4 + 1)) * INT64_C(1'000'000'000);
}
static void quit(vconn *v) {
 mtx_lock(&v->lock);
 gwclose(v);
 v->live= false;
 cnd_signal(&v->gone);
 mtx_unlock(&v->lock);
}
static int64_t step(vconn *v, int64_t now) {
 mtx_lock(&v->lock);
 const uint32_t rev= v->rev;
 bool busy= v->io || v->renew || now >= v->timer;
 if(v->renew) {
  v->renew= v->dead= false;
  v->attempts= 0;
  v->why= nullptr;
  gwclose(v);
  if(v->identify) v->nexttry= now;
 }
 if(busy) gwstep(v, now);
 int tell= v->fault ? 0 : vplay(v, now);
 if(busy && v->ws) {
  const webrc r= wsflush(v->ws);
  if(!v->fault && r != wcok && r != wcwriting) v->fault= "gateway connection";
 }
 if(v->fault) {
  fail(v, now);
  busy= true;
 }
 if(v->rev != rev) tell= 2;
 if(busy) {
  const int64_t timers[]= {v->giveup, v->nextbeat, v->nextprobe, v->nextping};
  v->timer= v->nexttry;
  for(size_t i= 0; i < _Countof(timers); ++i)
   if(timers[i] < v->timer) v->timer= timers[i];
 }
 int64_t due= vdue(v);
 if(v->timer < due) due= v->timer;
 mtx_unlock(&v->lock);
 if(tell) wakeup(v->wake, tell == 2);
 return due;
}
static int loop(void *arg) {
 vline *l= arg;
 vconn **ready= nullptr;
 size_t livecap= 0, readycap= 0;
 for(;;) {
  mtx_lock(&l->lock);
  for(vconn *v; (v= l->poked);) {
   l->poked= v->next;
   v->woken= false;
   if(!v->seat) {
    v->seat= ++l->seats;
    l->live= growarray(l->live, &livecap, l->seats + 1, 64, sizeof(*l->live));
    ready= growarray(ready, &readycap, l->seats, 64, sizeof(vconn *));
    l->live[l->seats].v= v;
   }
   l->live[v->seat].due= 0;
   if(!v->stop) continue;
   l->live[v->seat]= l->live[l->seats--];
   l->live[v->seat].v->seat= v->seat;
   quit(v);
  }
  mtx_unlock(&l->lock);
  const int64_t now= monons();
  size_t n= 0;
  for(size_t i= 1; i <= l->seats; ++i)
   if(l->live[i].due <= now) ready[n++]= l->live[i].v;
  for(size_t i= 0; i < n; ++i) {
   vconn *v= ready[i];
   if(i + 2 < n) warm(ready[i + 2], offsetof(vconn, user));
   if(i + 1 < n) warm(ready[i + 1]->first, 640);
   l->live[v->seat].due= step(v, now);
  }
  vflush(l);
  int64_t due= INT64_MAX;
  for(size_t i= 1; i <= l->seats; ++i)
   if(l->live[i].due < due) due= l->live[i].due;
  timerfd_settime(l->alarm, TFD_TIMER_ABSTIME, &(struct itimerspec){.it_value= {due / 1'000'000'000, due % 1'000'000'000}}, nullptr);
  struct epoll_event events[64];
  const int hits= epoll_wait(l->poller, events, _Countof(events), -1);
  for(int i= 0; i < hits; ++i) {
   vconn *v= events[i].data.ptr;
   if(!v) continue;
   v->io= true;
   l->live[v->seat].due= 0;
  }
 }
}
static void poke(vconn *v, bool stop) {
 vline *l= v->line;
 mtx_lock(&l->lock);
 const bool ring= !v->woken;
 v->stop= stop;
 if(ring) {
  v->woken= true;
  v->next= l->poked;
  l->poked= v;
 }
 mtx_unlock(&l->lock);
 if(ring) eventfd_write(l->bell, 1);
}
void vpoke(vconn *v) { poke(v, false); }
static vline *pick(void) {
 cpu_set_t cores;
 vline *l= lines;
 sched_getaffinity(0, sizeof(cores), &cores);
 const int most= CPU_COUNT(&cores);
 mtx_lock(&lock);
 for(int i= 1; i < most; ++i)
  if(l->count >= 512 && lines[i].count < l->count) l= lines + i;
 ++l->count;
 if(!l->poller) {
  thrd_t thread;
  l->poller= epoll_create1(EPOLL_CLOEXEC);
  l->bell= eventfd(0, EFD_CLOEXEC);
  l->alarm= timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
  epoll_ctl(l->poller, EPOLL_CTL_ADD, l->bell, &(struct epoll_event){.events= EPOLLIN | EPOLLET});
  epoll_ctl(l->poller, EPOLL_CTL_ADD, l->alarm, &(struct epoll_event){.events= EPOLLIN | EPOLLET});
  l->batch= malloc(sizeof(*l->batch));
  l->udp= socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  setsockopt(l->udp, SOL_SOCKET, SO_RCVBUF, &(int){16384}, sizeof(int));
  thrd_create(&thread, loop, l);
  thrd_detach(thread);
 }
 mtx_unlock(&lock);
 return l;
}
vconn *vopen(wake *w) {
 vconn *v= calloc(1, sizeof(*v));
 v->wake= w;
 v->line= pick();
 v->endms= -1;
 v->last= &v->first;
 v->live= true;
 gwclose(v);
 randbytes((uint8_t *)&v->sequence, sizeof(v->sequence));
 randbytes((uint8_t *)&v->timestamp, sizeof(v->timestamp));
 vpoke(v);
 return v;
}
static void redial(vconn *v, char *identify) {
 free(v->identify);
 v->identify= identify;
 v->rev+= v->ready;
 v->ready= false;
 v->renew= true;
 mtx_unlock(&v->lock);
 vpoke(v);
}
void vdial(vconn *v, strview user, const char *guild, const vstate *to) {
 json b= {};
 add(&b, "{\"op\":0,\"d\":{\"max_dave_protocol_version\":1,\"server_id\":\"%s\",\"user_id\":\"%s\",\"session_id\":\"%s\",\"token\":\"%s\"}}", guild, user.data, to->session.data,
     to->token.data);
 mtx_lock(&v->lock);
 snprintf(v->url, sizeof(v->url), "https://%s/?v=8", to->endpoint.data);
 asciiuint(user.data, user.size, 10, UINT64_MAX, &v->user);
 asciiuint(to->channel.data, to->channel.size, 10, UINT64_MAX, &v->channel);
 redial(v, b.data);
}
void vhangup(vconn *v) {
 mtx_lock(&v->lock);
 redial(v, nullptr);
}
bool vclosed(vconn *v) {
 mtx_lock(&v->lock);
 const bool closed= !v->renew && !v->dial && !v->ws;
 mtx_unlock(&v->lock);
 return closed;
}
void vfree(vconn *v) {
 poke(v, true);
 mtx_lock(&v->lock);
 while(v->live) cnd_wait(&v->gone, &v->lock);
 mtx_unlock(&v->lock);
 mtx_lock(&lock);
 --v->line->count;
 mtx_unlock(&lock);
 free(v->identify);
 vcut(&v->first);
 vcut(&v->spare);
 vcut(&v->stock);
 free(v);
}
vstat vstats(vconn *v) {
 mtx_lock(&v->lock);
 const vstat s= {
 .status= {v->ready, v->awaiting, v->closecode, v->pingms, v->why},
 .sent= v->sent,
 .lost= v->lost,
 .endms= v->endms,
 .queued= v->count,
 .room= v->count < slots ? slots - v->count : 0,
 .rev= v->rev,
 .stutter= v->stutter,
 };
 v->stutter.count= 0;
 if(!v->stock) {
  v->stock= v->spare;
  v->spare= nullptr;
 }
 mtx_unlock(&v->lock);
 return s;
}
void vpause(vconn *v, bool paused) {
 mtx_lock(&v->lock);
 const bool changed= v->paused != paused;
 v->paused= paused;
 if(changed) v->streak= 0;
 mtx_unlock(&v->lock);
 if(changed) vpoke(v);
}
