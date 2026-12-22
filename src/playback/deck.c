// SPDX-License-Identifier: Apache-2.0
#include "state.h"
typedef struct deckline { Deck *first, *last; } deckline;
static mtx_t pool;
static cnd_t work;
static deckline hot, cold;
static unsigned workers, running, queued, lazy;
static int64_t pressure;
static int worker(void *);
static bool hire(void) {
 thrd_t thread;
 if(thrd_create(&thread, worker, nullptr) != thrd_success) return false;
 thrd_detach(thread);
 ++workers;
 return true;
}
static void staff(void) {
 const unsigned demand = queued - lazy + running;
 if(demand < workers || demand < 2) return;
 pressure = mono_ms();
 if(demand > workers && workers < 96) hire();
}
static void enqueue(Deck *d) {
 deckline *line = d->hot ? &hot : &cold;
 d->busy = true;
 d->next = nullptr;
 wakedisarm(&d->signal);
 if(line->first) line->last->next = d;
 else line->first = d;
 line->last = d;
 ++queued;
}
static void nudge(wake *w, bool now) {
 Deck *d = (Deck *)w;
 mtx_lock(&pool);
 const bool idle = !d->busy;
 now = now && (idle || d->lazy);
 if(idle) {
  enqueue(d);
  d->lazy = true;
  ++lazy;
 }
 if(now) {
  d->lazy = false;
  --lazy;
  staff();
 }
 mtx_unlock(&pool);
 if(now) cnd_signal(&work);
}
static bool await(void) {
 while(!queued) {
  if(workers - running < 2) {
   cnd_wait(&work, &pool);
   continue;
  }
  if(mono_ms() - pressure >= 5000) return false;
  struct timespec until;
  timespec_get(&until, TIME_UTC);
  until.tv_sec += 5;
  cnd_timedwait(&work, &pool, &until);
 }
 return true;
}
static plr *take(Deck *d) {
 if(!atomic_load_explicit(&d->pending, memory_order_relaxed)) return nullptr;
 mtx_lock(&d->lock);
 plr *next = atomic_exchange_explicit(&d->pending, nullptr, memory_order_acquire);
 d->rev = next->track ? next->srcrev : 0;
 if(!deckquit(d)) atomic_store_explicit(&d->cancel, false, memory_order_release);
 mtx_unlock(&d->lock);
 return next;
}
static int worker(void *) {
#ifdef __x86_64__
 __builtin_ia32_ldmxcsr(0x9fc0);
#endif
 unsigned burst = 0;
 mtx_lock(&pool);
 while(await()) {
  deckline *line = hot.first && (!cold.first || burst < 8) ? &hot : &cold;
  Deck *d = line->first;
  line->first = d->next;
  burst = line == &hot ? burst + 1 : 0;
  lazy -= d->lazy;
  d->lazy = false;
  --queued;
  ++running;
  mtx_unlock(&pool);
  bool progress = true;
  uint64_t seen = 0;
  for(int i = 0; i < 12 && progress && !deckquit(d); ++i) {
   seen = wakegen(&d->signal);
   plr *next = take(d);
   if(next) deckapply(d, next);
   else progress = deckstep(d);
  }
  const bool over = deckquit(d);
  if(over) deckclose(d);
  mtx_lock(&pool);
  --running;
  if(over) {
   Service *service = d->service;
   atomic_store_explicit(&d->finished, true, memory_order_release);
   servicewake(service);
   continue;
  }
  d->busy = false;
  d->hot = d->started && d->pipe && !d->eof && d->status.ready && (!d->now->paused || d->pausing);
  if(!progress && wakearm(&d->signal, seen)) continue;
  enqueue(d);
  staff();
  if(queued > 1) cnd_signal(&work);
 }
 --workers;
 mtx_unlock(&pool);
 return 0;
}
Deck *deckcreate(Service *service, strview user, plr *first) {
 mtx_lock(&pool);
 const bool up = workers || hire();
 mtx_unlock(&pool);
 Deck *d = up ? calloc(1, sizeof(*d)) : nullptr;
 if(!d) return nullptr;
 d->signal.ready = nudge;
 d->service = service;
 d->tail = &d->events;
 d->rev = first->srcrev;
 textcopyz(d->user, user);
 atomic_init(&d->lyrics_ms, INT64_MAX);
 d->voice = voiceopen(&d->signal);
 if(!d->voice) {
  free(d);
  return nullptr;
 }
 atomic_init(&d->pending, first);
 wakenotify(&d->signal, true);
 return d;
}
void deckupdate(Deck *d, plr *next) {
 mtx_lock(&d->lock);
 plr *old = atomic_exchange_explicit(&d->pending, next, memory_order_release);
 if(!next->track || next->srcrev != d->rev) cancelnow(&d->cancel);
 mtx_unlock(&d->lock);
 plrfree(old);
 wakenotify(&d->signal, true);
}
void deckstop(Deck *d, bool announce) {
 if(!d) return;
 mtx_lock(&d->lock);
 d->announce |= announce;
 atomic_store_explicit(&d->stopping, true, memory_order_release);
 cancelnow(&d->cancel);
 mtx_unlock(&d->lock);
 wakenotify(&d->signal, true);
}
bool deckdone(const Deck *d) { return atomic_load_explicit(&d->finished, memory_order_acquire); }
void deckfree(Deck *d) {
 if(!d) return;
 mtx_lock(&pool);
 mtx_unlock(&pool);
 voicefree(d->voice);
 plrfree(atomic_load_explicit(&d->pending, memory_order_relaxed));
 plrfree(d->now);
 free(d);
}
void deckemit(Deck *d, const deckevent *e) {
 deckevent *event = malloc(sizeof(*event));
 if(!event) return;
 *event = *e;
 mtx_lock(&d->lock);
 event->who = d->now;
 atomic_fetch_add_explicit(&d->now->refs, 1, memory_order_relaxed);
 *d->tail = event;
 d->tail = &event->next;
 mtx_unlock(&d->lock);
 servicewake(d->service);
}
deckevent *deckevents(Deck *d) {
 mtx_lock(&d->lock);
 deckevent *events = d->events;
 d->events = nullptr;
 d->tail = &d->events;
 mtx_unlock(&d->lock);
 return events;
}
void deckstuck(Deck *d, int64_t now) {
 int_fast64_t since = atomic_load_explicit(&d->waiting, memory_order_relaxed);
 if(!since || now < since + 10000 || !atomic_compare_exchange_strong_explicit(&d->waiting, &since, 0, memory_order_relaxed, memory_order_relaxed)) return;
 deckemit(d, &(deckevent){.kind = trackstuck, .position_ms = atomic_load_explicit(&d->sent_ms, memory_order_acquire)});
}
void decklyric(Deck *d, int64_t position_ms) {
 if(d) atomic_store_explicit(&d->lyrics_ms, position_ms, memory_order_relaxed);
}
bool deckpos(Deck *d, uint64_t gen, int64_t *position_ms) {
 mtx_lock(&d->lock);
 const bool current = d->now && d->now->trackgen == gen && !atomic_load_explicit(&d->pending, memory_order_relaxed);
 if(current) *position_ms = atomic_load_explicit(&d->sent_ms, memory_order_acquire);
 mtx_unlock(&d->lock);
 return current;
}
bool deckhangup(const Deck *d) { return !atomic_load_explicit(&d->pending, memory_order_relaxed) && voiceclosed(d->voice); }
bool deckminute(const Deck *d, uint64_t *sent, uint64_t *lost) {
 const uint64_t minute = atomic_load_explicit(&d->minute, memory_order_relaxed);
 *sent = minute >> 32;
 *lost = minute & UINT32_MAX;
 return minute;
}
