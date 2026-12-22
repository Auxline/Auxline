// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "link.h"
#include <openssl/rand.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <yyjson.h>
static mtx_t lock;
static voiceconn *joining;
static int poller, bell;
void voicewatch(int fd, uint32_t events, voiceconn *v) { epoll_ctl(poller, events ? EPOLL_CTL_ADD : EPOLL_CTL_DEL, fd, &(struct epoll_event){.events = events, .data.ptr = v}); }
static void fail(voiceconn *v, int64_t now) {
 v->why = v->fault;
 v->fault = nullptr;
 gwclose(v);
 uint32_t jitter;
 RAND_bytes((uint8_t *)&jitter, sizeof(jitter));
 const uint32_t most = ((const uint8_t[]){3, 6, 12, 24, 30})[v->attempts];
 if(v->attempts < 4) ++v->attempts;
 if(!v->dead) v->nexttry = now + (most - jitter % (most / 4 + 1)) * INT64_C(1'000'000'000);
}
static bool step(voiceconn *v, int64_t now) {
 mtx_lock(&v->lock);
 if(atomic_load_explicit(&v->stop, memory_order_relaxed)) {
  gwclose(v);
  v->live = false;
  cnd_signal(&v->gone);
  mtx_unlock(&v->lock);
  return false;
 }
 const uint32_t rev = v->rev;
 if(v->renew) {
  v->renew = v->dead = false;
  v->attempts = 0;
  v->why = nullptr;
  gwclose(v);
  if(v->identify) v->nexttry = now;
 }
 gwstep(v, now);
 int tell = v->fault ? 0 : voiceplay(v, now);
 if(v->ws) {
  const webrc r = wsflush(v->ws);
  if(!v->fault && r != wcok && r != wcwriting) v->fault = "gateway connection";
 }
 if(v->fault) fail(v, now);
 if(v->rev != rev) tell = 2;
 v->due = voicedue(v);
 const int64_t timers[] = {v->nexttry, v->giveup, v->nextbeat, v->nextprobe, v->nextping};
 for(size_t i = 0; i < _Countof(timers); ++i)
  if(timers[i] < v->due) v->due = timers[i];
 mtx_unlock(&v->lock);
 if(tell) wakenotify(v->wake, tell == 2);
 return true;
}
static int loop(void *) {
 voiceconn *live = nullptr;
 for(;;) {
  mtx_lock(&lock);
  while(joining) {
   voiceconn *v = joining;
   joining = v->next;
   v->next = live;
   live = v;
  }
  mtx_unlock(&lock);
  int64_t due = INT64_MAX;
  const int64_t now = mono_ns();
  for(voiceconn **at = &live; *at;) {
   voiceconn *v = *at, *next = v->next;
   if((atomic_load_explicit(&v->woken, memory_order_relaxed) && atomic_exchange_explicit(&v->woken, false, memory_order_acq_rel)) || now >= v->due) {
    if(!step(v, now)) {
     *at = next;
     continue;
    }
   }
   if(v->due < due) due = v->due;
   at = &v->next;
  }
  const int64_t left = due == INT64_MAX ? -1 : due - mono_ns();
  struct epoll_event events[64];
  const int n = epoll_wait(poller, events, _Countof(events), due == INT64_MAX ? -1 : left > 0 ? (int)((left + 999'999) / 1'000'000) : 0);
  for(int i = 0; i < n; ++i) {
   voiceconn *v = events[i].data.ptr;
   if(!v) eventfd_read(bell, &(eventfd_t){});
   else {
    v->io = true;
    v->due = 0;
   }
  }
 }
}
void voicepoke(voiceconn *v) {
 if(!atomic_exchange_explicit(&v->woken, true, memory_order_acq_rel)) eventfd_write(bell, 1);
}
static bool boot(void) {
 static bool up;
 if(!poller) {
  poller = epoll_create1(EPOLL_CLOEXEC);
  bell = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  voicewatch(bell, EPOLLIN, nullptr);
 }
 thrd_t thread;
 if(up) return true;
 if(thrd_create(&thread, loop, nullptr) != thrd_success) return false;
 thrd_detach(thread);
 return up = true;
}
voiceconn *voiceopen(wake *w) {
 voiceconn *v = calloc(1, sizeof(*v));
 if(!v) return nullptr;
 v->wake = w;
 v->udp = -1;
 v->end_ms = -1;
 v->live = true;
 gwclose(v);
 RAND_bytes((uint8_t *)&v->sequence, sizeof(v->sequence));
 RAND_bytes((uint8_t *)&v->timestamp, sizeof(v->timestamp));
 mtx_lock(&lock);
 const bool up = boot();
 if(up) {
  v->next = joining;
  joining = v;
 }
 mtx_unlock(&lock);
 if(up) return v;
 free(v);
 return nullptr;
}
static void redial(voiceconn *v, char *identify) {
 free(v->identify);
 v->identify = identify;
 v->rev += v->ready;
 v->ready = false;
 v->renew = true;
 mtx_unlock(&v->lock);
 voicepoke(v);
}
bool voicedial(voiceconn *v, const voicecreds *c) {
 uint64_t user, channel;
 weburl url;
 char text[sizeof(v->url)];
 snprintf(text, sizeof(text), "https://%.*s/?v=8", (int)c->endpoint.size, c->endpoint.data);
 if(!asciiuint(c->user.data, c->user.size, 10, UINT64_MAX, &user) || !asciiuint(c->channel.data, c->channel.size, 10, UINT64_MAX, &channel) || !urlparse(textfrom(text), &url))
  return false;
 yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
 yyjson_mut_val *root = yyjson_mut_obj(doc);
 yyjson_mut_doc_set_root(doc, root);
 yyjson_mut_obj_add_int(doc, root, "op", 0);
 yyjson_mut_val *d = yyjson_mut_obj_add_obj(doc, root, "d");
 yyjson_mut_obj_add_int(doc, d, "max_dave_protocol_version", 1);
 yyjson_mut_obj_add_strn(doc, d, "server_id", c->guild.data, c->guild.size);
 yyjson_mut_obj_add_strn(doc, d, "user_id", c->user.data, c->user.size);
 yyjson_mut_obj_add_strn(doc, d, "session_id", c->session.data, c->session.size);
 yyjson_mut_obj_add_strn(doc, d, "token", c->token.data, c->token.size);
 char *identify = yyjson_mut_write(doc, 0, nullptr);
 yyjson_mut_doc_free(doc);
 if(!identify) return false;
 mtx_lock(&v->lock);
 memcpy(v->url, text, sizeof(text));
 v->user = user;
 v->channel = channel;
 redial(v, identify);
 return true;
}
void voicehangup(voiceconn *v) {
 mtx_lock(&v->lock);
 redial(v, nullptr);
}
bool voiceclosed(voiceconn *v) {
 mtx_lock(&v->lock);
 const bool closed = !v->renew && !v->dial && !v->ws;
 mtx_unlock(&v->lock);
 return closed;
}
void voicefree(voiceconn *v) {
 atomic_store_explicit(&v->stop, true, memory_order_relaxed);
 voicepoke(v);
 mtx_lock(&v->lock);
 while(v->live) cnd_wait(&v->gone, &v->lock);
 mtx_unlock(&v->lock);
 free(v->identify);
 free(v);
}
voicestat voicestats(voiceconn *v) {
 mtx_lock(&v->lock);
 const voicestat s = {
 .fault = v->why,
 .sent = v->sent,
 .lost = v->lost,
 .end_ms = v->end_ms,
 .ping_ms = v->ping_ms,
 .queued = v->count,
 .rev = v->rev,
 .closecode = v->closecode,
 .ready = v->ready,
 .waitdave = v->awaiting,
 .full = v->count == _Countof(v->frames),
 .stutter = v->stutter,
 };
 v->stutter.count = 0;
 mtx_unlock(&v->lock);
 return s;
}
void voicepause(voiceconn *v, bool paused) {
 mtx_lock(&v->lock);
 const bool changed = v->paused != paused;
 v->paused = paused;
 if(changed) v->streak = 0;
 mtx_unlock(&v->lock);
 if(changed) voicepoke(v);
}
