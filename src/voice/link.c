// SPDX-License-Identifier: Apache-2.0
#include "json.h"
#include "voice/voice.h"
static mutex lock;
static vline lines[1024];
void vwatch(int fd, u32 events, vconn *v) { epctl(v->line->poller, events ? epadd : epdel, fd, &(struct epev){.events= events, .data.ptr= v}); }
static void fail(vconn *v, i64 now) {
 v->why= v->fault;
 v->fault= nullptr;
 gwclose(v);
 u32 jitter;
 getrandom(&jitter, sizeof(jitter), 0);
 const u32 most= ((const u8[]){0, 3, 6, 12, 30})[v->attempts];
 if(v->attempts < 4) ++v->attempts;
 if(!v->dead) v->nexttry= now + (most - jitter % (most / 4 + 1)) * INT64_C(1'000'000'000);
}
static void quit(vconn *v) {
 mlock(&v->lock);
 gwclose(v);
 v->live= false;
 cndwake(&v->gone);
 munlock(&v->lock);
}
static i64 step(vconn *v, i64 now) {
 mlock(&v->lock);
 const u32 rev= v->rev;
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
  const i64 timers[]= {v->giveup, v->nextbeat, v->nextprobe, v->nextping};
  v->timer= v->nexttry;
  for(uz i= 0; i < countof(timers); ++i)
   if(timers[i] < v->timer) v->timer= timers[i];
 }
 i64 due= vdue(v);
 if(v->timer < due) due= v->timer;
 munlock(&v->lock);
 if(tell) wakeup(v->wake, tell == 2);
 return due;
}
static int loop(void *arg) {
 vline *l= arg;
 vconn **ready= nullptr;
 uz livecap= 0, readycap= 0;
 for(;;) {
  mlock(&l->lock);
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
  munlock(&l->lock);
  const i64 now= monons();
  uz n= 0;
  for(uz i= 1; i <= l->seats; ++i)
   if(l->live[i].due <= now) ready[n++]= l->live[i].v;
  for(uz i= 0; i < n; ++i) {
   vconn *v= ready[i];
   if(i + 2 < n) warm(ready[i + 2], offsetof(vconn, user));
   if(i + 1 < n) warm(ready[i + 1]->first, 640);
   l->live[v->seat].due= step(v, now);
  }
  vflush(l);
  i64 due= i64max;
  for(uz i= 1; i <= l->seats; ++i)
   if(l->live[i].due < due) due= l->live[i].due;
  tmset(l->alarm, abstime, &(struct itimerspec){.first= {due / 1'000'000'000, due % 1'000'000'000}}, nullptr);
  struct epev events[64];
  const int hits= epwait(l->poller, events, countof(events), -1);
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
 mlock(&l->lock);
 const bool ring= !v->woken;
 v->stop= stop;
 if(ring) {
  v->woken= true;
  v->next= l->poked;
  l->poked= v;
 }
 munlock(&l->lock);
 if(ring) evwrite(l->bell, 1);
}
void vpoke(vconn *v) { poke(v, false); }
static vline *pick(void) {
 cpuset cores;
 vline *l= lines;
 cpusof(0, sizeof(cores), &cores);
 const int most= cpucount(&cores);
 mlock(&lock);
 for(int i= 1; i < most; ++i)
  if(l->count >= 512 && lines[i].count < l->count) l= lines + i;
 ++l->count;
 if(!l->poller) {
  thrd thread;
  l->poller= epnew(epexec);
  l->bell= eventfd(0, efdexec);
  l->alarm= tmnew(monot, tfdexec);
  epctl(l->poller, epadd, l->bell, &(struct epev){.events= EPOLLIN | EPOLLET});
  epctl(l->poller, epadd, l->alarm, &(struct epev){.events= EPOLLIN | EPOLLET});
  l->batch= malloc(sizeof(*l->batch));
  l->udp= socket(af4, dgram | sockexec, 0);
  setsockopt(l->udp, solsock, rcvbuf, &(int){16384}, sizeof(int));
  thnew(&thread, loop, l);
  thfree(thread);
 }
 munlock(&lock);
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
 getrandom(&v->sequence, sizeof(v->sequence), 0);
 getrandom(&v->timestamp, sizeof(v->timestamp), 0);
 vpoke(v);
 return v;
}
static void redial(vconn *v, char *identify) {
 free(v->identify);
 v->identify= identify;
 v->rev+= v->ready;
 v->ready= false;
 v->renew= true;
 munlock(&v->lock);
 vpoke(v);
}
void vdial(vconn *v, strview user, const char *guild, const vstate *to) {
 json b= {};
 add(&b, "{\"op\":0,\"d\":{\"max_dave_protocol_version\":1,\"server_id\":\"%s\",\"user_id\":\"%s\",\"session_id\":\"%s\",\"token\":\"%s\"}}", guild, user.data, to->session.data,
     to->token.data);
 mlock(&v->lock);
 snprintf(v->url, sizeof(v->url), "https://%s/?v=8", to->endpoint.data);
 asciiuint(user.data, user.size, 10, u64max, &v->user);
 asciiuint(to->channel.data, to->channel.size, 10, u64max, &v->channel);
 redial(v, b.data);
}
void vhangup(vconn *v) {
 mlock(&v->lock);
 redial(v, nullptr);
}
bool vclosed(vconn *v) {
 mlock(&v->lock);
 const bool closed= !v->renew && !v->dial && !v->ws;
 munlock(&v->lock);
 return closed;
}
void vfree(vconn *v) {
 poke(v, true);
 mlock(&v->lock);
 while(v->live) cndwait(&v->gone, &v->lock);
 munlock(&v->lock);
 mlock(&lock);
 --v->line->count;
 munlock(&lock);
 free(v->identify);
 vcut(&v->first);
 vcut(&v->spare);
 vcut(&v->stock);
 free(v);
}
vstat vstats(vconn *v) {
 mlock(&v->lock);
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
 munlock(&v->lock);
 return s;
}
void vpause(vconn *v, bool paused) {
 mlock(&v->lock);
 const bool changed= v->paused != paused;
 v->paused= paused;
 if(changed) v->streak= 0;
 munlock(&v->lock);
 if(changed) vpoke(v);
}
