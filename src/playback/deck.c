// SPDX-License-Identifier: Apache-2.0
#include "service/service.h"
static void *pack(uz head, strview **fields, uz count) {
 uz size= head;
 for(uz i= 0; i < count; ++i) size+= fields[i]->size + 1;
 char *data= malloc(size), *at= data + head;
 for(uz i= 0; i < count; ++i) {
  *fields[i]= textcopyz(at, *fields[i]);
  at+= fields[i]->size + 1;
 }
 return data;
}
static void retain(auint *refs) {
 if(refs) aadd(refs, 1, relaxed);
}
static void release(auint *refs) {
 if(refs && asub(refs, 1, acqrel) == 1) free(refs);
}
plr *plrclone(const plr *p) {
 plr *copy= malloc(sizeof(*copy));
 *copy= *p;
 ainit(&copy->refs, 1);
 retain((auint *)copy->track);
 retain((auint *)copy->voice);
 if(p->userdata.size) copy->userdata= textcopyz(malloc(p->userdata.size + 1), p->userdata);
 return copy;
}
void plrfree(plr *p) {
 if(!p || asub(&p->refs, 1, acqrel) > 1) return;
 release((auint *)p->track);
 release((auint *)p->voice);
 textfree(p->userdata);
 free(p);
}
void plrtrack(plr *p, const trackref *track, strview dub) {
 trackdata *data= nullptr;
 if(track) {
  trackdata copy= {.view= *track, .dub= dub};
  trackref *t= &copy.view;
  data= pack(sizeof(*data), (strview *[]){&t->title, &t->author, &t->ident, &t->srcname, &t->uri, &t->arturl, &t->isrc, &copy.dub}, 8);
  *data= copy;
  ainit(&data->refs, 1);
 }
 release((auint *)p->track);
 p->track= data;
 p->posms= track ? track->posms : 0;
 p->endms= 0;
 p->playing= p->started= false;
 textfree(p->userdata);
 p->userdata= (strview){};
}
void plrvoice(plr *p, const vstate *voice) {
 vstate *data= nullptr;
 if(voice) {
  vstate copy= *voice;
  data= pack(sizeof(*data), (strview *[]){&copy.token, &copy.session, &copy.endpoint, &copy.channel}, 4);
  *data= copy;
  ainit(&data->refs, 1);
 }
 release((auint *)p->voice);
 p->voice= data;
 p->status= (vstatus){.pingms= -1};
 p->playing= false;
}
typedef struct deckline { Deck *first, *last; } deckline;
static mutex pool;
static cond work;
static deckline hot, cold;
static unsigned workers, running, queued, lazy;
static i64 pressure, calm;
static int worker(void *);
static void hire(void) {
 thrd thread;
 thnew(&thread, worker, nullptr);
 thfree(thread);
 ++workers;
}
static void staff(const Deck *d) {
 const i64 now= monoms();
 const bool enough= queued - lazy + running <= workers;
 if(enough) calm= now;
 if(enough || (d->hot && !aload(&d->pending, relaxed) && now - calm < 10)) return;
 calm= pressure= now;
 hire();
}
static void enqueue(Deck *d) {
 deckline *line= d->hot ? &hot : &cold;
 d->busy= true;
 d->next= nullptr;
 wakeoff(&d->signal);
 if(line->first) line->last->next= d;
 else line->first= d;
 line->last= d;
 ++queued;
}
static void nudge(wake *w, bool now) {
 Deck *d= (Deck *)w;
 mlock(&pool);
 const bool idle= !d->busy, call= now && (idle || d->lazy);
 if(idle) {
  enqueue(d);
  d->lazy= true;
  ++lazy;
 }
 if(call) {
  d->lazy= false;
  --lazy;
 }
 if(now) staff(d);
 munlock(&pool);
 if(call) cndwake(&work);
}
static bool await(void) {
 while(!queued) {
  if(workers - running < 2) {
   cndwait(&work, &pool);
   continue;
  }
  if(monoms() - pressure >= 5000) return false;
  struct timespec until;
  tsget(&until, utc);
  until.sec+= 5;
  cndtill(&work, &pool, &until);
 }
 return true;
}
static plr *take(Deck *d) {
 if(!aload(&d->pending, relaxed)) return nullptr;
 mlock(&d->lock);
 plr *next= aswap(&d->pending, nullptr, acq);
 d->rev= next->track ? next->srcrev : 0;
 if(!deckquit(d)) astore(&d->cancel, false, rel);
 munlock(&d->lock);
 return next;
}
static int worker(void *) {
#ifdef x86
 __builtin_ia32_ldmxcsr(0x9fc0);
#endif
 unsigned burst= 0;
 mlock(&pool);
 while(await()) {
  deckline *line= hot.first && (!cold.first || burst < 8) ? &hot : &cold;
  Deck *d= line->first;
  line->first= d->next;
  burst= line == &hot ? burst + 1 : 0;
  lazy-= d->lazy;
  if(d->lazy && queued - 1 > lazy) staff(d), cndwake(&work);
  d->lazy= false;
  --queued;
  ++running;
  munlock(&pool);
  bool progress= true;
  u64 seen= 0;
  for(int i= 0; i < 12 && progress && !deckquit(d); ++i) {
   seen= wakegen(&d->signal);
   plr *next= take(d);
   if(next) deckapply(d, next);
   else progress= deckstep(d);
  }
  const bool over= deckquit(d);
  if(over) deckclose(d);
  mlock(&pool);
  --running;
  if(over) {
   Service *service= d->service;
   astore(&d->finished, true, rel);
   svcwake(service);
   continue;
  }
  d->busy= false;
  d->hot= d->started && d->pipe && !d->eof && d->status.ready && !d->now->paused;
  if(!progress && wakearm(&d->signal, seen)) continue;
  enqueue(d);
  staff(d);
  if(queued > 1) cndwake(&work);
 }
 --workers;
 munlock(&pool);
 return 0;
}
Deck *decknew(Service *service, strview user, plr *first) {
 mlock(&pool);
 if(!workers) hire();
 munlock(&pool);
 Deck *d= calloc(1, sizeof(*d));
 d->signal.ready= nudge;
 d->service= service;
 d->tail= &d->events;
 d->rev= first->srcrev;
 textcopyz(d->user, user);
 ainit(&d->lrcms, i64max);
 d->voice= vopen(&d->signal);
 ainit(&d->pending, first);
 wakeup(&d->signal, true);
 return d;
}
void decksync(Deck *d, plr *next) {
 mlock(&d->lock);
 plr *old= aswap(&d->pending, next, rel);
 if(!next->track || next->srcrev != d->rev) cancelnow(&d->cancel);
 munlock(&d->lock);
 plrfree(old);
 wakeup(&d->signal, true);
}
void deckstop(Deck *d, bool announce) {
 if(!d) return;
 mlock(&d->lock);
 d->announce|= announce;
 astore(&d->stopping, true, rel);
 cancelnow(&d->cancel);
 munlock(&d->lock);
 wakeup(&d->signal, true);
}
bool deckdone(const Deck *d) { return aload(&d->finished, acq); }
void deckfree(Deck *d) {
 if(!d) return;
 mlock(&pool);
 munlock(&pool);
 vfree(d->voice);
 plrfree(aload(&d->pending, relaxed));
 plrfree(d->now);
 free(d->meter);
 free(d);
}
void deckemit(Deck *d, const deckevent *e) {
 deckevent *event= malloc(sizeof(*event));
 *event= *e;
 mlock(&d->lock);
 event->who= d->now;
 aadd(&d->now->refs, 1, relaxed);
 *d->tail= event;
 d->tail= &event->next;
 munlock(&d->lock);
 if(e->kind != plrupdate) svcwake(d->service);
}
deckevent *deckevs(Deck *d) {
 mlock(&d->lock);
 deckevent *events= d->events;
 d->events= nullptr;
 d->tail= &d->events;
 munlock(&d->lock);
 return events;
}
void deckstuck(Deck *d, i64 now) {
 i64 since= aload(&d->waiting, relaxed);
 if(!since || now < since + 10000 || !acas(&d->waiting, &since, 0, relaxed, relaxed)) return;
 deckemit(d, &(deckevent){.kind= trackjam, .posms= aload(&d->sentms, acq)});
}
void decklyric(Deck *d, i64 posms) {
 if(d) astore(&d->lrcms, posms, relaxed);
}
bool deckpos(Deck *d, u64 gen, i64 *posms) {
 mlock(&d->lock);
 const bool current= d->now && d->now->trackgen == gen && !aload(&d->pending, relaxed);
 if(current) *posms= aload(&d->sentms, acq);
 munlock(&d->lock);
 return current;
}
bool deckhang(const Deck *d) { return !aload(&d->pending, relaxed) && vclosed(d->voice); }
bool deckmin(const Deck *d, u64 *sent, u64 *lost) {
 const u64 minute= aload(&d->minute, relaxed);
 *sent= minute >> 32;
 *lost= minute & u32max;
 return minute;
}
