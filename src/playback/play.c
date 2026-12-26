// SPDX-License-Identifier: Apache-2.0
#include "service/service.h"
static void report(Deck *d, bool playing) {
 d->reportms= playing ? monoms() : 0;
 deckemit(d, &(deckevent){.kind= plrupdate, .posms= d->pos, .sentat= wallms(), .playing= playing, .status= d->status});
}
static void stutter(const Deck *d, stutlog s) {
 if(!s.count) return;
 const i64 from= s.posms / 1000, to= s.endms / 1000;
 char count[24]= "", range[32]= "";
 if(s.count > 1) snprintf(count, sizeof(count), " %lux", s.count);
 if(to != from) snprintf(range, sizeof(range), "...%ld:%02ld", to / 60, to % 60);
 logline(logwarn, "player", "stutter%s · %s · %ld:%02ld%s · %s%s", count, d->now->guild, from / 60, from % 60, range, s.count > 1 ? "max " : "", logms(s.maxms).text);
}
static void seekat(Deck *d, i64 ms) {
 vclear(d->voice);
 d->meterms= 0;
 d->startms= d->tailms= d->pos= ms;
 astore(&d->sentms, ms, rel);
}
static void drop(Deck *d) {
 seekat(d, d->pos);
 pipefree(d->pipe);
 d->pipe= nullptr;
 d->eof= false;
}
static void finish(Deck *d, endreason reason) {
 if(d->now && d->now->track && !d->done) {
  stutter(d, stuttered(d->voice));
  deckemit(d, &(deckevent){.kind= trackend, .posms= d->pos, .reason= reason});
 }
 d->started= false;
 d->done= true;
 drop(d);
}
static void fail(Deck *d, mstatus code, const char *why) {
 if(gaveup(&d->cancel)) return;
 if(d->pipe && d->tailms != d->lostms && (code == nonetwork || code == timedout || code == noaccess)) {
  d->lostms= d->startms= d->tailms;
  pipefree(d->pipe);
  d->pipe= nullptr;
  d->eof= false;
  return;
 }
 deckemit(d, &(deckevent){.kind= trackbad, .posms= d->pos, .code= code, .why= why});
 finish(d, endfailed);
}
static void tune(Deck *d, const plr *old) {
 const plr *p= d->now;
 if(p->fltfade >= 0) pipeease(d->pipe, ((u32)p->fltfade + framems - 1) / framems);
 pipevol(d->pipe, p->volume);
 if(p->bitrate) piperate(d->pipe, p->bitrate);
 levelson(d->pipe, p->audiolevels);
 if(!old || memcmp(&old->filters, &p->filters, sizeof(p->filters))) pipeflt(d->pipe, &p->filters);
}
static void load(Deck *d) {
 const plr *p= d->now;
 const trackref *track= &p->track->view;
 const config *config= d->service->config;
 const pipeopts options= {.track= track, .startms= d->startms, .endms= p->endms, .bitrate= (int)config->bitrate, .fadelen= (config->fade + framems - 1) / framems};
 if(p->endms && d->startms >= p->endms) {
  d->eof= true;
  return;
 }
 u32 format= 0;
 for(int left= 3; !d->pipe;) {
  const char *why= "could not load the source";
  mediain *input;
  mstatus rc= d->pick ? mediaok : pickplay(track, nomatch, &d->cancel, &d->pick, &why);
  if(rc == mediaok) rc= playsrc(d->pick, format, &d->cancel, p->track->dub, &input, &why);
  if(rc == mediaok) {
   rc= pipeopen(&options, input, &d->pipe, &why);
   ++format;
  }
  if(gaveup(&d->cancel)) return;
  if(rc != mediaok && (!--left || rc != nonetwork) && (!d->pick || (rc= pickplay(track, rc, &d->cancel, &d->pick, &why), format= 0, left= 3, rc != mediaok)))
   return fail(d, rc, why);
 }
 d->reportms= monoms();
 tune(d, nullptr);
}
static void seek(Deck *d) {
 const plr *p= d->now;
 const i64 from= d->pos, to= p->seekto;
 const char *why= "unable to seek";
 mstatus rc= mediaok;
 d->lostms= -1;
 seekat(d, to);
 if(d->done) d->started= p->started;
 d->done= false;
 d->eof= to && to == p->track->view.lenms;
 if(d->pipe && !d->eof) {
  const i64 begun= monoms();
  rc= pipeseek(d->pipe, to, &why);
  const i64 ms= monoms() - begun;
  if(gaveup(&d->cancel)) return;
  if(ms >= 450 || rc != mediaok)
   logline(logwarn, "player", "%s · %s · %ld:%02ld → %ld:%02ld%s · %s", rc == mediaok ? "slow seek" : "seek", p->guild, from / 60000, from / 1000 % 60, to / 60000, to / 1000 % 60,
           rc == mediaok ? "" : " · failed", logms(ms).text);
 }
 if(rc == mediaok) deckemit(d, &(deckevent){.kind= seekev, .posms= d->pos});
 else fail(d, rc, why);
}
static void trim(Deck *d) {
 const char *why= "could not change the end time";
 bool more= false;
 const mstatus rc= pipeend(d->pipe, d->now->endms, d->tailms, &more, &why);
 if(gaveup(&d->cancel)) return;
 d->eof= !more;
 if(rc != mediaok) fail(d, rc, why);
}
static void rewire(Deck *d) {
 const plr *p= d->now;
 d->status= (vstatus){.pingms= -1};
 if(p->voice) vdial(d->voice, textfrom(d->user), p->guild, p->voice);
 else vhangup(d->voice);
}
static i64 endof(const frameview *f) { return (i64)(f->samplepos / (pcmrate / 1000)) + framems; }
static bool fade(Deck *d, unsigned ms) {
 const int tail= vtail(d->voice);
 const char *why;
 i64 end= d->tailms;
 if(!tail) return false;
 if(tail > 1) {
  piperamp(d->pipe, ms, false);
  for(frameview f; ramping(d->pipe) < 0 && pipenext(d->pipe, &f, &why) == mediaok && f.size; end= endof(&f)) vpush(d->voice, (strview){(const char *)f.data, f.size}, -1);
 }
 seekat(d, end);
 return true;
}
void deckapply(Deck *d, plr *next) {
 plr *old= d->now;
 const bool had= old && old->track, swapped= (old ? old->track : nullptr) != next->track, rewired= !old || old->vgen != next->vgen;
 const bool sought= had && !swapped && old->seekgen != next->seekgen, trimmed= had && !swapped && old->endms != next->endms;
 const bool waspaused= old && old->paused, toggled= waspaused != next->paused || (old && old->pausegen != next->pausegen);
 const int own= swapped || sought ? next->seekfade : next->pausefade;
 const unsigned ramp= own < 0 ? d->service->config->fade : (unsigned)own;
 const bool again= d->later == next, faded= d->later || ((swapped || sought || next->paused) && ramp && d->pipe && !waspaused && !rewired && fade(d, ramp));
 if(!again) plrfree(d->later);
 d->later= faded && !again && (!next->track || next->paused) ? next : nullptr;
 if(d->later) return;
 if(swapped || rewired || sought || toggled) {
  if(old) stutter(d, stuttered(d->voice));
  d->waited= 0;
 }
 if(swapped) {
  finish(d, next->track ? endswap : endstop);
  free(d->pick);
  d->pick= nullptr;
  d->done= false;
  seekat(d, next->posms);
 }
 mlock(&d->lock);
 d->now= next;
 munlock(&d->lock);
 if(rewired) rewire(d);
 if(d->pipe) tune(d, old);
 if(d->pipe && !next->paused && (faded || waspaused)) piperamp(d->pipe, ramp, true);
 if(sought) seek(d);
 if(trimmed && d->pipe) trim(d);
 if(toggled) vpause(d->voice, next->paused);
 if(next->paused && !waspaused && d->started) report(d, false);
 plrfree(old);
}
static void countmin(Deck *d, const vstat *s, i64 now) {
 d->steady&= !d->now->paused && d->pipe && s->status.ready && !s->status.waitdave;
 if(now - d->minuteat < 60000) return;
 astore(&d->minute, d->steady ? (s->sent - d->minsent) << 32 | (s->lost - d->minlost) : 0, relaxed);
 d->minuteat= now;
 d->minsent= s->sent;
 d->minlost= s->lost;
 d->steady= true;
}
static void hear(Deck *d, const vstat *s, i64 now) {
 stutter(d, s->stutter);
 countmin(d, s, now);
 if(s->rev != d->vrev) {
  d->vrev= s->rev;
  d->status= s->status;
  deckemit(d, &(deckevent){.kind= vevent, .posms= d->pos, .ms= now, .status= d->status});
 }
 if(s->endms < 0 || s->endms == d->pos) return;
 d->pos= s->endms;
 astore(&d->sentms, d->pos, rel);
 i64 line= aload(&d->lrcms, relaxed);
 if(d->pos >= line && acas(&d->lrcms, &line, i64max, relaxed, relaxed)) svcwake(d->service);
 if(d->meterms && d->pos >= d->meterms) {
  d->meterms= 0;
  deckemit(d, &(deckevent){.kind= levelev, .posms= d->pos, .levels= *d->meter});
 }
 if(!d->started) {
  d->started= true;
  deckemit(d, &(deckevent){.kind= trackon, .posms= d->pos, .sentat= wallms(), .ms= d->waited ? now - d->waited : 0});
 }
 if(now - d->reportms >= 1000) report(d, !d->now->paused && s->status.ready);
}
static bool fetch(Deck *d) {
 const plr *p= d->now;
 const char *why= "audio pipeline failed";
 frameview f;
 const mstatus rc= pipenext(d->pipe, &f, &why);
 if(gaveup(&d->cancel)) return false;
 if(rc != mediaok) return fail(d, rc, why), false;
 if(!f.size) return d->eof= true, false;
 d->tailms= endof(&f);
 if(p->endms && d->tailms > p->endms) d->tailms= p->endms;
 const metersnap *levels= lvltake(d->pipe);
 if(levels) {
  d->meter= memcpy(realloc(d->meter, sizeof(*levels)), levels, sizeof(*levels));
  d->meterms= d->tailms;
 }
 vpush(d->voice, (strview){(const char *)f.data, f.size}, d->tailms);
 return true;
}
bool deckstep(Deck *d) {
 const vstat s= vstats(d->voice);
 const i64 now= monoms();
 hear(d, &s, now);
 const plr *p= d->now;
 if(d->later) return (!s.status.ready || !s.queued) && (deckapply(d, d->later), true);
 if(!p->track || d->done || p->paused || (!s.status.ready && (d->pipe || d->eof))) {
  d->waited= 0;
  return false;
 }
 if(!d->started && !d->waited) d->waited= now;
 if(!d->pipe && !d->eof) return load(d), true;
 if(d->eof) {
  if(s.queued) return false;
  finish(d, enddone);
  return true;
 }
 astore(&d->waiting, d->started ? now : 0, relaxed);
 uz left= s.room;
 while(left && fetch(d)) --left;
 astore(&d->waiting, 0, relaxed);
 return left;
}
void deckclose(Deck *d) {
 if(d->announce) finish(d, endstop);
 drop(d);
 plrfree(d->later);
 free(d->pick);
 vhangup(d->voice);
}
