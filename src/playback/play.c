// SPDX-License-Identifier: Apache-2.0
#include "../audio.h"
#include "log.h"
#include "state.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
static void report(Deck *d, bool playing) {
 d->report_ms = playing ? mono_ms() : 0;
 deckemit(d, &(deckevent){.kind = updateplayer, .position_ms = d->pos, .sentat = wall_ms(), .playing = playing, .status = d->status});
}
static void stutter(const Deck *d, stutterlog s) {
 if(!s.count) return;
 const int64_t from = s.position_ms / 1000, to = s.end_ms / 1000;
 char count[24] = "", range[32] = "";
 if(s.count > 1) snprintf(count, sizeof(count), " %" PRIu64 "x", s.count);
 if(to != from) snprintf(range, sizeof(range), "...%" PRId64 ":%02" PRId64, to / 60, to % 60);
 logline(logwarn, "player", "stutter%s · %s · %" PRId64 ":%02" PRId64 "%s · %s%s", count, d->now->guild, from / 60, from % 60, range, s.count > 1 ? "max " : "",
         log_ms(s.max_ms).text);
}
static void seekat(Deck *d, int64_t ms) {
 voiceclear(d->voice);
 d->hasframe = false;
 d->meter_ms = 0;
 d->start_ms = d->tail_ms = d->pos = ms;
 atomic_store_explicit(&d->sent_ms, ms, memory_order_release);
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
  deckemit(d, &(deckevent){.kind = trackend, .position_ms = d->pos, .reason = reason});
 }
 d->started = d->seeking = false;
 d->done = true;
 drop(d);
}
static void fail(Deck *d, mediastatus code, const char *why) {
 if(d->pipe && d->pos != d->lost_ms && (code == nonetwork || code == timedout || code == noaccess)) {
  d->lost_ms = d->pos;
  drop(d);
  return;
 }
 deckemit(d, &(deckevent){.kind = trackerror, .position_ms = d->pos, .code = code, .why = why});
 finish(d, endfailed);
}
static void tune(Deck *d, const plr *old) {
 const plr *p = d->now;
 if(p->filterfade >= 0) pipesmooth(d->pipe, ((uint32_t)p->filterfade + frame_ms - 1) / frame_ms);
 pipevolume(d->pipe, p->volume);
 if(p->bitrate) pipebitrate(d->pipe, p->bitrate);
 levelson(d->pipe, p->audiolevels);
 if((!old || memcmp(&old->filters, &p->filters, sizeof(p->filters))) && !pipefilters(d->pipe, &p->filters)) fail(d, nomemory, "could not apply filters");
}
static void load(Deck *d) {
 const plr *p = d->now;
 const trackref *track = &p->track->view;
 const config *config = d->service->config;
 const pipeopts options = {
 .track = track, .start_ms = d->start_ms, .end_ms = p->end_ms, .bitrate = (int)config->opusbitrate, .fadeframes = (config->filterramp + frame_ms - 1) / frame_ms};
 if(p->end_ms && d->start_ms >= p->end_ms) {
  d->eof = true;
  return;
 }
 uint32_t format = 0;
 for(int left = textis(track->sourcename, "http") ? 1 : 3; !d->pipe;) {
  const char *why = "could not load the source";
  mediain *input;
  mediastatus rc = d->pick ? mediaok : pickplay(track, nomatch, &d->cancel, &d->pick, &why);
  if(rc == mediaok) rc = resolveplay(d->pick, format, &d->cancel, p->track->dub, &input, &why);
  if(rc == mediaok) {
   rc = pipeopen(&options, input, &d->pipe, &why);
   ++format;
  }
  if(gaveup(&d->cancel)) return;
  if(rc != mediaok && (!--left || rc != nonetwork) &&
     (!d->pick || track->stream || textis(track->sourcename, "http") || (rc = pickplay(track, rc, &d->cancel, &d->pick, &why), format = 0, left = 3, rc != mediaok)))
   return fail(d, rc, why);
 }
 d->report_ms = mono_ms();
 tune(d, nullptr);
}
static unsigned rampof(int player, unsigned config) { return player < 0 ? config : (unsigned)player; }
static void seek(Deck *d) {
 const plr *p = d->now;
 const int64_t from = d->pos, to = d->seek_ms;
 const char *why = "unable to seek";
 mediastatus rc = mediaok;
 if(d->seeking && d->pipe) piperamp(d->pipe, seekfade, rampof(p->seekfade, d->service->config->seekramp), true);
 d->seeking = false;
 d->lost_ms = -1;
 seekat(d, to);
 if(d->done) d->started = p->started;
 d->done = false;
 d->eof = to && to == p->track->view.length_ms;
 if(d->pipe && !d->eof) {
  const int64_t begun = mono_ms();
  rc = pipeseek(d->pipe, to, &why);
  const int64_t ms = mono_ms() - begun;
  if(gaveup(&d->cancel)) return;
  if(ms >= 450 || rc != mediaok)
   logline(logwarn, "player", "%s · %s · %" PRId64 ":%02" PRId64 " → %" PRId64 ":%02" PRId64 "%s · %s", rc == mediaok ? "slow seek" : "seek", p->guild, from / 60000,
           from / 1000 % 60, to / 60000, to / 1000 % 60, rc == mediaok ? "" : " · failed", log_ms(ms).text);
 }
 if(rc == mediaok) deckemit(d, &(deckevent){.kind = seekev, .position_ms = d->pos});
 else fail(d, rc, why);
}
static void trim(Deck *d) {
 const int64_t at = d->hasframe ? (int64_t)(d->frame.samplepos / (pcmrate / 1000)) : d->tail_ms;
 const char *why = "could not change the end time";
 bool more = false;
 const mediastatus rc = pipeend(d->pipe, d->now->end_ms, at, &more, &why);
 if(gaveup(&d->cancel)) return;
 d->hasframe = false;
 d->eof = !more;
 if(rc != mediaok) fail(d, rc, why);
}
static void rewire(Deck *d) {
 const plr *p = d->now;
 const voicestate *v = p->voice;
 d->status = (voicestatus){.ping_ms = -1};
 if(v && voicedial(d->voice,
                   &(voicecreds){.user = textfrom(d->user), .guild = textfrom(p->guild), .channel = v->channel, .session = v->session, .token = v->token, .endpoint = v->endpoint}))
  return;
 voicehangup(d->voice);
 if(v) deckemit(d, &(deckevent){.kind = trackerror, .position_ms = d->pos, .fromvoice = true, .code = badmedia, .why = "could not connect voice"});
}
void deckapply(Deck *d, plr *next) {
 plr *old = d->now;
 const config *config = d->service->config;
 const bool had = old && old->track, swapped = (old ? old->track : nullptr) != next->track, rewired = !old || old->voicegen != next->voicegen;
 const bool sought = had && !swapped && old->seekgen != next->seekgen, trimmed = had && !swapped && old->end_ms != next->end_ms;
 const bool waspaused = old && old->paused, toggled = waspaused != next->paused || (old && old->pausegen != next->pausegen);
 if(swapped || rewired || sought || toggled) {
  if(old) stutter(d, stuttered(d->voice));
  d->waited = 0;
 }
 if(swapped) {
  finish(d, next->track ? endreplaced : endstopped);
  free(d->pick);
  d->pick = nullptr;
  d->done = false;
  seekat(d, next->position_ms);
 }
 mtx_lock(&d->lock);
 d->now = next;
 mtx_unlock(&d->lock);
 if(rewired) rewire(d);
 if(d->pipe) tune(d, old);
 if(sought) {
  const unsigned ramp = rampof(next->seekfade, config->seekramp);
  d->seek_ms = next->seekto;
  if(ramp && d->pipe && !d->eof && d->status.ready && !next->paused && !rewired && d->seek_ms != next->track->view.length_ms) {
   if(!d->seeking) {
    voiceguard(d->voice, ramp);
    piperamp(d->pipe, seekfade, ramp, false);
   }
   d->seeking = true;
  } else {
   seek(d);
  }
 } else if(d->seeking && (rewired || next->paused)) {
  seek(d);
 }
 if(trimmed && d->pipe) trim(d);
 const bool jumped = swapped || rewired || sought || trimmed;
 if(toggled || (jumped && d->pausing)) {
  const unsigned ramp = rampof(next->pausefade, config->pauseramp);
  const bool fade = ramp && !jumped && d->pipe && !d->eof && d->status.ready;
  if(!next->paused) {
   d->pausing = false;
   if(waspaused && d->pipe) piperamp(d->pipe, pausefade, fade ? ramp : 0, true);
  } else if(jumped || !waspaused) {
   d->pausing = fade && d->started;
   if(d->pausing) voiceguard(d->voice, ramp);
   if(d->pipe) piperamp(d->pipe, pausefade, d->pausing ? ramp : 0, false);
  }
  voicepause(d->voice, next->paused && !d->pausing);
  if(toggled && next->paused && !d->pausing && d->started) report(d, false);
 }
 plrfree(old);
}
static void countminute(Deck *d, const voicestat *s, int64_t now) {
 d->steady &= !d->now->paused && d->pipe && s->ready && !s->waitdave;
 if(now - d->minuteat < 60000) return;
 atomic_store_explicit(&d->minute, d->steady ? (s->sent - d->minutesent) << 32 | (s->lost - d->minutelost) : 0, memory_order_relaxed);
 d->minuteat = now;
 d->minutesent = s->sent;
 d->minutelost = s->lost;
 d->steady = true;
}
static void listen(Deck *d, const voicestat *s) {
 const int64_t now = mono_ms();
 stutter(d, s->stutter);
 countminute(d, s, now);
 if(s->rev != d->voicerev) {
  d->voicerev = s->rev;
  d->status = (voicestatus){.ready = s->ready, .waitdave = s->waitdave, .closecode = s->closecode, .ping_ms = s->ping_ms, .fault = s->fault};
  deckemit(d, &(deckevent){.kind = voiceevent, .position_ms = d->pos, .ms = now, .status = d->status});
 }
 if(s->end_ms < 0 || s->end_ms == d->pos) return;
 d->pos = s->end_ms;
 atomic_store_explicit(&d->sent_ms, d->pos, memory_order_release);
 int_fast64_t line = atomic_load_explicit(&d->lyrics_ms, memory_order_relaxed);
 if(d->pos >= line && atomic_compare_exchange_strong_explicit(&d->lyrics_ms, &line, INT64_MAX, memory_order_relaxed, memory_order_relaxed)) servicewake(d->service);
 if(d->meter_ms && d->pos >= d->meter_ms) {
  d->meter_ms = 0;
  deckemit(d, &(deckevent){.kind = levelev, .position_ms = d->pos, .levels = d->meter});
 }
 if(!d->started) {
  d->started = true;
  deckemit(d, &(deckevent){.kind = trackstart, .position_ms = d->pos, .sentat = wall_ms(), .ms = d->waited ? now - d->waited : 0});
 }
 if(now - d->report_ms >= 1000) report(d, (!d->now->paused || d->pausing) && s->ready);
}
static bool push(Deck *d) {
 if(!voicepush(d->voice, (strview){(const char *)d->frame.data, d->frame.size}, d->frameend, !d->seeking && !d->now->paused)) return false;
 d->hasframe = false;
 d->tail_ms = d->frameend;
 return true;
}
static bool fetch(Deck *d) {
 const plr *p = d->now;
 const char *why = "audio pipeline failed";
 atomic_store_explicit(&d->waiting, d->started ? mono_ms() : 0, memory_order_relaxed);
 const mediastatus rc = pipenext(d->pipe, &d->frame, &why);
 atomic_store_explicit(&d->waiting, 0, memory_order_relaxed);
 if(gaveup(&d->cancel)) return true;
 if(rc != mediaok || !d->frame.size) {
  if(rc == mediaok) d->eof = true;
  else fail(d, rc, why);
  return true;
 }
 d->hasframe = true;
 d->frameend = (int64_t)(d->frame.samplepos / (pcmrate / 1000)) + frame_ms;
 if(p->end_ms && d->frameend > p->end_ms) d->frameend = p->end_ms;
 const metersnap *levels = p->audiolevels ? levelstake(d->pipe) : nullptr;
 if(levels) {
  d->meter = *levels;
  d->meter_ms = d->frameend;
 }
 return push(d);
}
bool deckstep(Deck *d) {
 const voicestat s = voicestats(d->voice);
 listen(d, &s);
 const plr *p = d->now;
 const bool live = p->track && !d->done;
 if(d->pausing && (!live || !s.ready || !d->pipe)) {
  d->pausing = false;
  if(d->pipe) piperamp(d->pipe, pausefade, 0, false);
  voicepause(d->voice, true);
 }
 if(!live || !s.ready || (p->paused && !d->pausing)) {
  d->waited = 0;
  return false;
 }
 if(!d->started && !d->waited) d->waited = mono_ms();
 const bool sought = d->seeking && (!d->pipe || d->eof || piperamping(d->pipe, seekfade) >= 0);
 if(sought || d->eof || (d->pausing && !piperamping(d->pipe, pausefade))) {
  if(d->hasframe) return push(d);
  if(s.queued) return false;
  if(sought) seek(d);
  else if(d->eof) finish(d, endfinished);
  else {
   d->pausing = false;
   voicepause(d->voice, true);
   report(d, false);
  }
  return true;
 }
 if(!d->pipe) {
  load(d);
  return true;
 }
 if(s.full) return false;
 return d->hasframe ? push(d) : fetch(d);
}
void deckclose(Deck *d) {
 if(d->announce) finish(d, endstopped);
 drop(d);
 free(d->pick);
 voicehangup(d->voice);
}
