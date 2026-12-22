// SPDX-License-Identifier: Apache-2.0
#include "service.h"
static int worker(void *data) {
 Service *s = data;
 mtx_lock(&s->lock);
 for(;;) {
  ++s->idle;
  while(!s->todo && !atomic_load_explicit(&s->stopping, memory_order_relaxed)) cnd_wait(&s->ready, &s->lock);
  --s->idle;
  if(atomic_load_explicit(&s->stopping, memory_order_relaxed)) break;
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
 mtx_unlock(&s->lock);
 return 0;
}
void jobadd(Service *s, job *j) {
 mtx_lock(&s->lock);
 if(s->todo) s->last->next = j;
 else s->todo = j;
 s->last = j;
 if(++s->queued > s->idle && s->threads < _Countof(s->workers) && thrd_create(&s->workers[s->threads], worker, s) == thrd_success) ++s->threads;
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
 mtx_unlock(&s->lock);
 cnd_broadcast(&s->ready);
 for(size_t i = 0; i < s->threads; ++i) thrd_join(s->workers[i], nullptr);
 jobsfinish(s);
 drain(s->todo);
}
