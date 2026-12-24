// SPDX-License-Identifier: Apache-2.0
#include "service.h"
static int worker(void *data) {
 Service *s = data;
 mtx_lock(&s->lock);
 for(;;) {
  struct timespec until;
  timespec_get(&until, TIME_UTC);
  until.tv_sec += 30;
  ++s->idle;
  while(!s->todo && !atomic_load_explicit(&s->stopping, memory_order_relaxed) && cnd_timedwait(&s->ready, &s->lock, &until) == thrd_success) {}
  --s->idle;
  if(!s->todo || atomic_load_explicit(&s->stopping, memory_order_relaxed)) break;
  job *j = s->todo;
  s->todo = j->next;
  --s->queued;
  ++s->active;
  mtx_unlock(&s->lock);
  j->work(j);
  mtx_lock(&s->lock);
  --s->active;
  j->next = s->finished;
  s->finished = j;
  servicewake(s);
 }
 --s->threads;
 cnd_signal(&s->ready);
 mtx_unlock(&s->lock);
 return 0;
}
void jobadd(Service *s, job *j) {
 mtx_lock(&s->lock);
 if(s->todo) s->last->next = j;
 else s->todo = j;
 s->last = j;
 thrd_t thread;
 if(++s->queued > s->idle && s->threads < 64 && thrd_create(&thread, worker, s) == thrd_success) {
  thrd_detach(thread);
  ++s->threads;
 }
 mtx_unlock(&s->lock);
 cnd_signal(&s->ready);
}
static void drain(job *j) {
 while(j) {
  job *next = j->next;
  j->done(j);
  j = next;
 }
}
void jobsfinish(Service *s) {
 mtx_lock(&s->lock);
 job *list = s->finished;
 s->finished = nullptr;
 mtx_unlock(&s->lock);
 drain(list);
}
void jobsstop(Service *s) {
 mtx_lock(&s->lock);
 atomic_store_explicit(&s->stopping, true, memory_order_relaxed);
 cnd_broadcast(&s->ready);
 while(s->threads) cnd_wait(&s->ready, &s->lock);
 mtx_unlock(&s->lock);
 jobsfinish(s);
 drain(s->todo);
}
