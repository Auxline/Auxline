// SPDX-License-Identifier: Apache-2.0
#include "../audio.h"
#include "log.h"
#include "state.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
static void report(Deck *d, bool playing) {
 d->reportms = playing ? monoms() : 0;
 deckemit(d, &(deckevent){.kind = plrupdate, .posms = d->pos, .sentat = wallms(), .playing = playing, .status = d->status});
}
static void stutter(const Deck *d, stutlog s) {
 if(!s.count) return;
 const int64_t from = s.posms / 1000, to = s.endms / 1000;
 char count[24] = "", range[32] = "";
 if(s.count > 1) snprintf(count, sizeof(count), " %" PRIu64 "x", s.count);
 if(to != from) snprintf(range, sizeof(range), "...%" PRId64 ":%02" PRId64, to / 60, to % 60);
 logline(logwarn, "player", "stutter%s · %s · %" PRId64 ":%02" PRId64 "%s · %s%s", count, d->now->guild, from / 60, from % 60, range, s.count > 1 ? "max " : "",
         logms(s.maxms).text);
}
static void seekat(Deck *d, int64_t ms) {
 vclear(d->voice);
 d->meterms = 0;
 d->startms = d->tailms = d->pos = ms;
 atomic_store_explicit(&d->sentms, ms, memory_order_release);
}
static void drop(Deck *d) {
 seekat(d, d->pos);
 pipefree(d->pipe);
 d->pipe = nullptr;
 d->eof = false;
}
static void finish(Deck *d, endreason reason) {
 if(d->now && d->now->track && !d->done) {
  stutter(d, stuttered(d->voice));
  deckemit(d, &(deckevent){.kind = trackend, .posms = d->pos, .reason = reason});
 }
 d->started = false;
 d->done = true;
 drop(d);
}
static void fail(Deck *d, mstatus code, const char *why) {
 if(gaveup(&d->cancel)) return;
 if(d->pipe && d->tailms != d->lostms && (code == nonetwork || code == timedout || code == noaccess)) {
  d->lostms = d->startms = d->tailms;
  pipefree(d->pipe);
  d->pipe = nullptr;
  d->eof = false;
  return;
 }
 deckemit(d, &(deckevent){.kind = trackbad, .posms = d->pos, .code = code, .why = why});
 finish(d, endfailed);
}
static void tune(Deck *d, const plr *old) {
 const plr *p = d->now;
 if(p->fltfade >= 0) pipeease(d->pipe, ((uint32_t)p->fltfade + framems - 1) / framems);
 pipevol(d->pipe, p->volume);
 if(p->bitrate) piperate(d->pipe, p->bitrate);
 levelson(d->pipe, p->audiolevels);
 if(!old || memcmp(&old->filters, &p->filters, sizeof(p->filters))) pipeflt(d->pipe, &p->filters);
}
static void load(Deck *d) {
 const plr *p = d->now;
 const trackref *track = &p->track->view;
 const config *config = d->service->config;
 const pipeopts options = {.track = track, .startms = d->startms, .endms = p->endms, .bitrate = (int)config->opuskbps, .fadelen = (config->fade + framems - 1) / framems};
 if(p->endms && d->startms >= p->endms) {
  d->eof = true;
  return;
 }
 uint32_t format = 0;
 for(int left = 3; !d->pipe;) {
  const char *why = "could not load the source";
  mediain *input;
  mstatus rc = d->pick ? mediaok : pickplay(track, nomatch, &d->cancel, &d->pick, &why);
  if(rc == mediaok) rc = playsrc(d->pick, format, &d->cancel, p->track->dub, &input, &why);
  if(rc == mediaok) {
   rc = pipeopen(&options, input, &d->pipe, &why);
   ++format;
  }
  if(gaveup(&d->cancel)) return;
  if(rc != mediaok && (!--left || rc != nonetwork) && (!d->pick || (rc = pickplay(track, rc, &d->cancel, &d->pick, &why), format = 0, left = 3, rc != mediaok)))
   return fail(d, rc, why);
 }
 d->reportms = monoms();
 tune(d, nullptr);
}
static void seek(Deck *d) {
 const plr *p = d->now;
 const int64_t from = d->pos, to = p->seekto;
 const char *why = "unable to seek";
 mstatus rc = mediaok;
 d->lostms = -1;
 seekat(d, to);
 if(d->done) d->started = p->started;
 d->done = false;
 d->eof = to && to == p->track->view.lenms;
 if(d->pipe && !d->eof) {
  const int64_t begun = monoms();
  rc = pipeseek(d->pipe, to, &why);
  const int64_t ms = monoms() - begun;
  if(gaveup(&d->cancel)) return;
  if(ms >= 450 || rc != mediaok)
   logline(logwarn, "player", "%s · %s · %" PRId64 ":%02" PRId64 " → %" PRId64 ":%02" PRId64 "%s · %s", rc == mediaok ? "slow seek" : "seek", p->guild, from / 60000,
           from / 1000 % 60, to / 60000, to / 1000 % 60, rc == mediaok ? "" : " · failed", logms(ms).text);
 }
 if(rc == mediaok) deckemit(d, &(deckevent){.kind = seekev, .posms = d->pos});
 else fail(d, rc, why);
}
static void trim(Deck *d) {
 const char *why = "could not change the end time";
 bool more = false;
 const mstatus rc = pipeend(d->pipe, d->now->endms, d->tailms, &more, &why);
 if(gaveup(&d->cancel)) return;
 d->eof = !more;
 if(rc != mediaok) fail(d, rc, why);
}
static void rewire(Deck *d) {
 const plr *p = d->now;
 const vstate *v = p->voice;
 d->status = (vstatus){.pingms = -1};
 if(v) vdial(d->voice, &(vcreds){.user = textfrom(d->user), .guild = textfrom(p->guild), .channel = v->channel, .session = v->session, .token = v->token, .endpoint = v->endpoint});
 else vhangup(d->voice);
}
static int64_t endof(const frameview *f) { return (int64_t)(f->samplepos / (pcmrate / 1000)) + framems; }
static bool fade(Deck *d, unsigned ms) {
 const int tail = vtail(d->voice);
 const char *why;
 int64_t end = d->tailms;
 if(!tail) return false;
 if(tail > 1) {
  piperamp(d->pipe, ms, false);
  for(frameview f; ramping(d->pipe) < 0 && pipenext(d->pipe, &f, &why) == mediaok && f.size; end = endof(&f)) vpush(d->voice, (strview){(const char *)f.data, f.size}, -1);
 }
 seekat(d, end);
 return true;
}
void deckapply(Deck *d, plr *next) {
 plr *old = d->now;
 const bool had = old && old->track, swapped = (old ? old->track : nullptr) != next->track, rewired = !old || old->vgen != next->vgen;
 const bool sought = had && !swapped && old->seekgen != next->seekgen, trimmed = had && !swapped && old->endms != next->endms;
 const bool waspaused = old && old->paused, toggled = waspaused != next->paused || (old && old->pausegen != next->pausegen);
 const int own = swapped || sought ? next->seekfade : next->pausefade;
 const unsigned ramp = own < 0 ? d->service->config->fade : (unsigned)own;
 const bool again = d->later == next, faded = d->later || ((swapped || sought || next->paused) && ramp && d->pipe && !waspaused && !rewired && fade(d, ramp));
 if(!again) plrfree(d->later);
 d->later = faded && !again && (!next->track || next->paused) ? next : nullptr;
 if(d->later) return;
 if(swapped || rewired || sought || toggled) {
  if(old) stutter(d, stuttered(d->voice));
  d->waited = 0;
 }
 if(swapped) {
  finish(d, next->track ? endswap : endstop);
  free(d->pick);
  d->pick = nullptr;
  d->done = false;
  seekat(d, next->posms);
 }
 mtx_lock(&d->lock);
 d->now = next;
 mtx_unlock(&d->lock);
 if(rewired) rewire(d);
 if(d->pipe) tune(d, old);
 if(d->pipe && !next->paused && (faded || waspaused)) piperamp(d->pipe, ramp, true);
 if(sought) seek(d);
 if(trimmed && d->pipe) trim(d);
 if(toggled) vpause(d->voice, next->paused);
 if(next->paused && !waspaused && d->started) report(d, false);
 plrfree(old);
}
static void countmin(Deck *d, const vstat *s, int64_t now) {
 d->steady &= !d->now->paused && d->pipe && s->ready && !s->waitdave;
 if(now - d->minuteat < 60000) return;
 atomic_store_explicit(&d->minute, d->steady ? (s->sent - d->minsent) << 32 | (s->lost - d->minlost) : 0, memory_order_relaxed);
 d->minuteat = now;
 d->minsent = s->sent;
 d->minlost = s->lost;
 d->steady = true;
}
static void hear(Deck *d, const vstat *s, int64_t now) {
 stutter(d, s->stutter);
 countmin(d, s, now);
 if(s->rev != d->vrev) {
  d->vrev = s->rev;
  d->status = (vstatus){.ready = s->ready, .waitdave = s->waitdave, .closecode = s->closecode, .pingms = s->pingms, .fault = s->fault};
  deckemit(d, &(deckevent){.kind = vevent, .posms = d->pos, .ms = now, .status = d->status});
 }
 if(s->endms < 0 || s->endms == d->pos) return;
 d->pos = s->endms;
 atomic_store_explicit(&d->sentms, d->pos, memory_order_release);
 int_fast64_t line = atomic_load_explicit(&d->lrcms, memory_order_relaxed);
 if(d->pos >= line && atomic_compare_exchange_strong_explicit(&d->lrcms, &line, INT64_MAX, memory_order_relaxed, memory_order_relaxed)) svcwake(d->service);
 if(d->meterms && d->pos >= d->meterms) {
  d->meterms = 0;
  deckemit(d, &(deckevent){.kind = levelev, .posms = d->pos, .levels = d->meter});
 }
 if(!d->started) {
  d->started = true;
  deckemit(d, &(deckevent){.kind = trackon, .posms = d->pos, .sentat = wallms(), .ms = d->waited ? now - d->waited : 0});
 }
 if(now - d->reportms >= 1000) report(d, !d->now->paused && s->ready);
}
static bool fetch(Deck *d) {
 const plr *p = d->now;
 const char *why = "audio pipeline failed";
 frameview f;
 const mstatus rc = pipenext(d->pipe, &f, &why);
 if(gaveup(&d->cancel)) return false;
 if(rc != mediaok) return fail(d, rc, why), false;
 if(!f.size) return d->eof = true, false;
 d->tailms = endof(&f);
 if(p->endms && d->tailms > p->endms) d->tailms = p->endms;
 const metersnap *levels = p->audiolevels ? lvltake(d->pipe) : nullptr;
 if(levels) {
  d->meter = *levels;
  d->meterms = d->tailms;
 }
 vpush(d->voice, (strview){(const char *)f.data, f.size}, d->tailms);
 return true;
}
bool deckstep(Deck *d) {
 const vstat s = vstats(d->voice);
 const int64_t now = monoms();
 hear(d, &s, now);
 const plr *p = d->now;
 if(d->later) return (!s.ready || !s.queued) && (deckapply(d, d->later), true);
 if(!p->track || d->done || !p->voice || p->paused || (!s.ready && (d->pipe || d->eof))) {
  d->waited = 0;
  return false;
 }
 if(!d->started && !d->waited) d->waited = now;
 if(!d->pipe && !d->eof) return load(d), true;
 if(d->eof) {
  if(s.queued) return false;
  finish(d, enddone);
  return true;
 }
 atomic_store_explicit(&d->waiting, d->started ? now : 0, memory_order_relaxed);
 size_t left = s.room;
 while(left && fetch(d)) --left;
 atomic_store_explicit(&d->waiting, 0, memory_order_relaxed);
 return left;
}
void deckclose(Deck *d) {
 if(d->announce) finish(d, endstop);
 drop(d);
 plrfree(d->later);
 free(d->pick);
 vhangup(d->voice);
}
