// SPDX-License-Identifier: Apache-2.0
#include "service.h"
static int worker(void *data) {
 Service *s= data;
 mtx_lock(&s->lock);
 for(;;) {
  struct timespec until;
  timespec_get(&until, TIME_UTC);
  until.tv_sec+= 5;
  ++s->idle;
  while(!s->todo && cnd_timedwait(&s->ready, &s->lock, &until) == thrd_success) {}
  --s->idle;
  if(!s->todo) break;
  job *j= s->todo;
  s->todo= j->next;
  --s->queued;
  ++s->active;
  mtx_unlock(&s->lock);
  j->work(j);
  mtx_lock(&s->lock);
  --s->active;
  j->next= s->finished;
  s->finished= j;
  svcwake(s);
 }
 --s->threads;
 mtx_unlock(&s->lock);
 return 0;
}
void jobadd(Service *s, job *j) {
 mtx_lock(&s->lock);
 if(s->todo) s->last->next= j;
 else s->todo= j;
 s->last= j;
 thrd_t thread;
 if(++s->queued > s->idle && s->threads < 64) {
  thrd_create(&thread, worker, s);
  thrd_detach(thread);
  ++s->threads;
 }
 mtx_unlock(&s->lock);
 cnd_signal(&s->ready);
}
void jobsend(Service *s) {
 mtx_lock(&s->lock);
 job *j= s->finished;
 s->finished= nullptr;
 mtx_unlock(&s->lock);
 while(j) {
  job *next= j->next;
  j->done(j);
  j= next;
 }
}
