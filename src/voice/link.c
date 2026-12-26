// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "grow.h"
#include "link.h"
#include <stddef.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
static mtx_t lock;
static vconn *poked;
static int poller, bell, alarm;
void vwatch(int fd, uint32_t events, vconn *v) { epoll_ctl(poller, events ? EPOLL_CTL_ADD : EPOLL_CTL_DEL, fd, &(struct epoll_event){.events = events, .data.ptr = v}); }
static void fail(vconn *v, int64_t now) {
 v->why = v->fault;
 v->fault = nullptr;
 gwclose(v);
 uint32_t jitter;
 randbytes((uint8_t *)&jitter, sizeof(jitter));
 const uint32_t most = ((const uint8_t[]){3, 6, 12, 24, 30})[v->attempts];
 if(v->attempts < 4) ++v->attempts;
 if(!v->dead) v->nexttry = now + (most - jitter % (most / 4 + 1)) * INT64_C(1'000'000'000);
}
static void quit(vconn *v) {
 mtx_lock(&v->lock);
 gwclose(v);
 v->live = false;
 cnd_signal(&v->gone);
 mtx_unlock(&v->lock);
}
static int64_t step(vconn *v, int64_t now) {
 mtx_lock(&v->lock);
 const uint32_t rev = v->rev;
 bool busy = v->io || v->renew || now >= v->timer;
 if(v->renew) {
  v->renew = v->dead = false;
  v->attempts = 0;
  v->why = nullptr;
  gwclose(v);
  if(v->identify) v->nexttry = now;
 }
 if(busy) gwstep(v, now);
 int tell = v->fault ? 0 : vplay(v, now);
 if(busy && v->ws) {
  const webrc r = wsflush(v->ws);
  if(!v->fault && r != wcok && r != wcwriting) v->fault = "gateway connection";
 }
 if(v->fault) {
  fail(v, now);
  busy = true;
 }
 if(v->rev != rev) tell = 2;
 if(busy) {
  const int64_t timers[] = {v->giveup, v->nextbeat, v->nextprobe, v->nextping};
  v->timer = v->nexttry;
  for(size_t i = 0; i < _Countof(timers); ++i)
   if(timers[i] < v->timer) v->timer = timers[i];
 }
 int64_t due = vdue(v);
 if(v->timer < due) due = v->timer;
 mtx_unlock(&v->lock);
 if(tell) wakeup(v->wake, tell == 2);
 return due;
}
static int loop(void *) {
 struct {
  int64_t due;
  vconn *v;
 } *live = nullptr;
 vconn **ready = nullptr;
 size_t count = 0, livecap = 0, readycap = 0;
 for(;;) {
  mtx_lock(&lock);
  for(vconn *v; (v = poked);) {
   poked = v->next;
   v->woken = false;
   if(!v->seat) {
    v->seat = ++count;
    live = growarray(live, &livecap, count + 1, 64, sizeof(*live));
    ready = growarray(ready, &readycap, count, 64, sizeof(vconn *));
    live[count].v = v;
   }
   live[v->seat].due = 0;
   if(!v->stop) continue;
   live[v->seat] = live[count--];
   live[v->seat].v->seat = v->seat;
   quit(v);
  }
  mtx_unlock(&lock);
  const int64_t now = monons();
  size_t n = 0;
  for(size_t i = 1; i <= count; ++i)
   if(live[i].due <= now) ready[n++] = live[i].v;
  for(size_t i = 0; i < n; ++i) {
   vconn *v = ready[i];
   if(i + 2 < n) warm(ready[i + 2], offsetof(vconn, user));
   if(i + 1 < n) warm(ready[i + 1]->first, 640);
   live[v->seat].due = step(v, now);
  }
  int64_t due = INT64_MAX;
  for(size_t i = 1; i <= count; ++i)
   if(live[i].due < due) due = live[i].due;
  timerfd_settime(alarm, TFD_TIMER_ABSTIME, &(struct itimerspec){.it_value = {due / 1'000'000'000, due % 1'000'000'000}}, nullptr);
  struct epoll_event events[64];
  const int hits = epoll_wait(poller, events, _Countof(events), -1);
  for(int i = 0; i < hits; ++i) {
   vconn *v = events[i].data.ptr;
   if(!v) continue;
   v->io = true;
   live[v->seat].due = 0;
  }
 }
}
static void poke(vconn *v, bool stop) {
 mtx_lock(&lock);
 const bool ring = !v->woken;
 v->stop = stop;
 if(ring) {
  v->woken = true;
  v->next = poked;
  poked = v;
 }
 mtx_unlock(&lock);
 if(ring) eventfd_write(bell, 1);
}
void vpoke(vconn *v) { poke(v, false); }
static void boot(void) {
 thrd_t thread;
 if(poller) return;
 poller = epoll_create1(EPOLL_CLOEXEC);
 bell = eventfd(0, EFD_CLOEXEC);
 alarm = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC);
 vwatch(bell, EPOLLIN | EPOLLET, nullptr);
 vwatch(alarm, EPOLLIN | EPOLLET, nullptr);
 thrd_create(&thread, loop, nullptr);
 thrd_detach(thread);
}
vconn *vopen(wake *w) {
 vconn *v = calloc(1, sizeof(*v));
 v->wake = w;
 v->udp = -1;
 v->endms = -1;
 v->last = &v->first;
 v->live = true;
 gwclose(v);
 randbytes((uint8_t *)&v->sequence, sizeof(v->sequence));
 randbytes((uint8_t *)&v->timestamp, sizeof(v->timestamp));
 mtx_lock(&lock);
 boot();
 mtx_unlock(&lock);
 vpoke(v);
 return v;
}
static void redial(vconn *v, char *identify) {
 free(v->identify);
 v->identify = identify;
 v->rev += v->ready;
 v->ready = false;
 v->renew = true;
 mtx_unlock(&v->lock);
 vpoke(v);
}
void vdial(vconn *v, const vcreds *c) {
 char *identify;
 asprintf(&identify, "{\"op\":0,\"d\":{\"max_dave_protocol_version\":1,\"server_id\":\"%.*s\",\"user_id\":\"%.*s\",\"session_id\":\"%.*s\",\"token\":\"%.*s\"}}",
          (int)c->guild.size, c->guild.data, (int)c->user.size, c->user.data, (int)c->session.size, c->session.data, (int)c->token.size, c->token.data);
 mtx_lock(&v->lock);
 snprintf(v->url, sizeof(v->url), "https://%.*s/?v=8", (int)c->endpoint.size, c->endpoint.data);
 asciiuint(c->user.data, c->user.size, 10, UINT64_MAX, &v->user);
 asciiuint(c->channel.data, c->channel.size, 10, UINT64_MAX, &v->channel);
 redial(v, identify);
}
void vhangup(vconn *v) {
 mtx_lock(&v->lock);
 redial(v, nullptr);
}
bool vclosed(vconn *v) {
 mtx_lock(&v->lock);
 const bool closed = !v->renew && !v->dial && !v->ws;
 mtx_unlock(&v->lock);
 return closed;
}
void vfree(vconn *v) {
 poke(v, true);
 mtx_lock(&v->lock);
 while(v->live) cnd_wait(&v->gone, &v->lock);
 mtx_unlock(&v->lock);
 free(v->identify);
 vcut(&v->first);
 vcut(&v->spare);
 vcut(&v->stock);
 free(v);
}
vstat vstats(vconn *v) {
 mtx_lock(&v->lock);
 const vstat s = {
 .fault = v->why,
 .sent = v->sent,
 .lost = v->lost,
 .endms = v->endms,
 .pingms = v->pingms,
 .queued = v->count,
 .room = v->count < slots ? slots - v->count : 0,
 .rev = v->rev,
 .closecode = v->closecode,
 .ready = v->ready,
 .waitdave = v->awaiting,
 .stutter = v->stutter,
 };
 v->stutter.count = 0;
 if(!v->stock) {
  v->stock = v->spare;
  v->spare = nullptr;
 }
 mtx_unlock(&v->lock);
 return s;
}
void vpause(vconn *v, bool paused) {
 mtx_lock(&v->lock);
 const bool changed = v->paused != paused;
 v->paused = paused;
 if(changed) v->streak = 0;
 mtx_unlock(&v->lock);
 if(changed) vpoke(v);
}
