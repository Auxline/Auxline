// SPDX-License-Identifier: Apache-2.0
#include "../audio.h"
#include "../protocol/filters.h"
#include "../protocol/encoded.h"
#include "clock.h"
#include "json.h"
#include "log.h"
#include "metrics.h"
#include "service.h"
#include "voice.h"
#include <stddefer.h>
player *playerfind(Service *s, const sess *c, strview guild) {
 player *p = s->players;
 while(p && (p->owner != c || !p->now || !textis(guild, p->now->guild))) p = p->next;
 return p;
}
void playerdrop(player *p, bool announce) {
 plrfree(p->now);
 p->now = nullptr;
 lyricsfree(p->lyrics);
 p->lyrics = nullptr;
 p->advance = false;
 deckstop(p->deck, announce);
}
static void addstate(json *b, const plr *p) {
 add(b, "{\"connected\":%s,\"ready\":%s,\"encrypting\":%s,\"ping\":%" PRId64 ",\"position\":%" PRId64 ",\"time\":%" PRId64, yes(p->status.ready), yes(p->status.ready),
     yes(p->status.waitdave), p->status.ping_ms, p->position_ms, wall_ms());
}
void addplayer(json *b, const plr *p) {
 const voicestate *v = p->voice ? p->voice : &(const voicestate){};
 add(b, "{\"filters\":");
 addfilters(b, &p->filters);
 add(b, ",\"guildId\":\"%s\",\"paused\":%s,\"audioLevels\":%s,\"state\":", p->guild, yes(p->paused), yes(p->audiolevels));
 addstate(b, p);
 add(b, "},\"track\":");
 if(p->track) {
  trackref track = p->track->view;
  track.position_ms = p->position_ms;
  writetrack(b, &track, (strview){}, true, p->userdata);
 } else {
  add(b, "null");
 }
 add(b, ",\"voice\":{\"channelId\":");
 if(p->voice) quote(b, v->channel);
 else add(b, "null");
 add(b, ",\"endpoint\":");
 quote(b, v->endpoint);
 add(b, ",\"sessionId\":");
 quote(b, v->session);
 add(b, ",\"token\":");
 quote(b, v->token);
 add(b, "},\"volume\":%d}", p->volume);
}
static void pushstate(Service *s, const player *p, int64_t sentat) {
 const plr *now = p->now;
 if(!now || !p->owner || !p->owner->connection) return;
 json b = {};
 add(&b, "{\"op\":\"playerUpdate\",\"guildId\":\"%s\",\"state\":", now->guild);
 addstate(&b, now);
 if(sentat) {
  const double rate = now->paused || !now->playing ? 0 : now->filters.present & 1U << timefilter ? (double)now->filters.timescale.speed * (double)now->filters.timescale.rate : 1;
  add(&b, ",\"sentAt\":%" PRId64 ",\"rate\":%.9g", sentat, rate);
 }
 add(&b, "}}");
 deliver(s, p->owner, &b);
}
bool commitplayer(Service *s, sess *c, player *p, plr *next) {
 if(!p) {
  p = calloc(1, sizeof(*p));
  if(!p) {
   plrfree(next);
   return false;
  }
  p->next = s->players;
  p->owner = c;
  s->players = p;
 }
 if(!p->now || p->now->voicegen != next->voicegen) p->ready = false;
 plrfree(p->now);
 p->now = next;
 pushstate(s, p, 0);
 if(!p->deck && !next->voice) return true;
 plr *copy = plrclone(next);
 if(!copy) return false;
 if(p->deck) {
  deckupdate(p->deck, copy);
  return true;
 }
 p->deck = deckcreate(s, textfrom(c->user), copy);
 if(!p->deck) plrfree(copy);
 return p->deck;
}
static bool ranged(yyjson_val *root, const char *key, int min, int max, int *out) {
 yyjson_val *value = yyjson_obj_get(root, key);
 if(!value) return true;
 *out = yyjson_get_int(value);
 return yyjson_is_int(value) && *out >= min && *out <= max;
}
static bool flag(yyjson_val *root, const char *key, bool *out) {
 yyjson_val *value = yyjson_obj_get(root, key);
 if(value) *out = yyjson_get_bool(value);
 return !value || yyjson_is_bool(value);
}
static bool settrack(plr *p, yyjson_val *track) {
 const strview encoded = jsonfield(track, "encoded");
 trackref *view = trackdecode(encoded);
 defer free(view);
 return view && plrtrack(p, view, encoded, jsonfield(track, "audioTrackId"));
}
static const char *apply(const Service *s, plr *p, yyjson_val *root, bool keep, int64_t now) {
 static const char bad[] = "invalid player patch";
 yyjson_val *track = yyjson_obj_get(root, "track"), *encoded = yyjson_obj_get(track, "encoded"), *next = yyjson_obj_get(root, "nextTrack"), *voice = yyjson_obj_get(root, "voice");
 yyjson_val *position = yyjson_obj_get(root, "position"), *end = yyjson_obj_get(root, "endTime"), *userdata = yyjson_obj_get(track, "userData"),
            *filters = yyjson_obj_get(root, "filters");
 const bool halt = yyjson_is_null(track) || yyjson_is_null(encoded), swap = halt || encoded, waspaused = p->paused;
 if(!ranged(root, "volume", 0, 1000, &p->volume) || !ranged(root, "bitrate", 32000, opusbps, &p->bitrate) || !ranged(root, "filterRamp", 0, 1000, &p->filterfade) ||
    !ranged(root, "seekRamp", 0, 1000, &p->seekfade) || !ranged(root, "pauseRamp", 0, 1000, &p->pausefade) || !flag(root, "audioLevels", &p->audiolevels))
  return bad;
 const char *error = filters ? readfilters(filters, s->config->filters, &p->filters) : nullptr;
 if(error) return error;
 if(next) {
  const strview text = jsonfield(next, "encoded");
  trackref *view = trackdecode(text);
  const bool ok = view || yyjson_is_null(next);
  free(view);
  if(!ok || !plrtext(&p->next, text)) return bad;
 }
 if(voice) {
  const voicestate state = {
  .token = jsonfield(voice, "token"), .session = jsonfield(voice, "sessionId"), .endpoint = jsonfield(voice, "endpoint"), .channel = jsonfield(voice, "channelId")};
  if(!yyjson_is_null(voice) && (!state.token.size || !state.session.size || !state.endpoint.size || !state.channel.size)) return bad;
  if(!plrvoice(p, yyjson_is_null(voice) ? nullptr : &state)) return bad;
 }
 if(swap && keep && p->track) return nullptr;
 if(halt) {
  plrtrack(p, nullptr, (strview){}, (strview){});
  p->paused = false;
 } else if(swap && !settrack(p, track)) {
  return bad;
 }
 if(!flag(root, "paused", &p->paused)) return bad;
 p->pausegen += p->paused != waspaused;
 if(yyjson_is_obj(userdata) && p->track) {
  size_t size;
  char *text = yyjson_val_write(userdata, 0, &size);
  textfree(p->userdata);
  p->userdata = (strview){text, size};
 }
 if(p->track && end) p->end_ms = yyjson_get_sint(end);
 if(swap) p->seek_ms = 0;
 if(position && (p->track || !swap)) {
  const trackref *t = p->track ? &p->track->view : nullptr;
  const int64_t at = yyjson_get_sint(position);
  if(!yyjson_is_int(position) || at < 0 || (t ? (!t->seekable && (at || !swap)) || (t->length_ms > 0 && at > t->length_ms) : at > 0)) return "position is outside the track";
  if(t) {
   ++p->seekgen;
   p->seekto = p->position_ms = at;
   p->seek_ms = now;
  }
 }
 return nullptr;
}
const char *playerpatch(Service *s, sess *c, strview guild, strview body, bool keep, unsigned *status) {
 yyjson_doc *doc = yyjson_read(body.data, body.size, YYJSON_READ_ALLOW_BOM);
 defer yyjson_doc_free(doc);
 yyjson_val *root = yyjson_doc_get_root(doc);
 const int64_t now = mono_ms();
 player *p = playerfind(s, c, guild);
 const plr *old = p ? p->now : nullptr;
 plr fresh = {.volume = 100, .filterfade = -1, .seekfade = -1, .pausefade = -1, .status.ping_ms = -1, .filters = filtersnone()};
 textcopyz(fresh.guild, guild);
 plr *next = plrclone(old ? old : &fresh);
 if(!next) return "out of memory";
 const char *error = yyjson_is_obj(root) ? apply(s, next, root, keep, now) : "invalid player patch";
 if(error) {
  plrfree(next);
  *status = 400;
  return error;
 }
 const trackdata *before = old ? old->track : nullptr;
 const bool swapped = next->track != before, rewired = yyjson_obj_get(root, "voice"), sought = next->seekgen != (old ? old->seekgen : 0);
 if(swapped || (before && (rewired || sought))) {
  next->trackgen = ++s->trackgens;
  next->playing = false;
 }
 if(rewired) next->voicegen = ++s->voicegens;
 if(swapped) {
  next->srcrev = next->trackgen;
  next->play_ms = next->paused ? 0 : now;
 }
 return commitplayer(s, c, p, next) ? nullptr : "could not start playback";
}
static void advance(Service *s, player *p, int64_t now) {
 trackref *track = trackdecode(p->now->next);
 plr *next = track ? plrclone(p->now) : nullptr;
 p->advance = false;
 if(next && plrtrack(next, track, next->next, (strview){}) && plrtext(&next->next, (strview){})) {
  next->trackgen = next->srcrev = ++s->trackgens;
  next->play_ms = next->paused ? 0 : now;
  next->seek_ms = 0;
  commitplayer(s, p->owner, p, next);
 } else {
  plrfree(next);
 }
 free(track);
}
static void logtrack(loglevel level, const char *action, const plr *p, const char *detail, int64_t ms) {
 const trackref *t = &p->track->view;
 const strview text = detail ? textfrom(detail) : t->sourcename;
 logline(level, "player", "%s · %s · %.*s%s%.*s%s%s", action, p->guild, (int)t->title.size, t->title.data, text.size ? " · " : "", (int)text.size, text.data, ms ? " · " : "",
         ms ? log_ms(ms).text : "");
}
static void logvoice(player *p, const deckevent *e) {
 const voicestatus *v = &e->status;
 const char *guild = e->who->guild;
 if(v->ready && !p->ready) {
  if(p->lost) logline(loginfo, "voice", "resumed · %s · %s", guild, log_ms(e->ms - p->lost_ms).text);
  p->lost = false;
 } else if(!v->ready && (p->ready || voicedead(v->closecode))) {
  metricdrop();
  if(v->closecode)
   logline(logwarn, "voice", "disconnected · %s · %u %s · %s", guild, (unsigned)v->closecode, voicewhy(v->closecode), voicedead(v->closecode) ? "waiting for bot" : "reconnecting");
  else logline(logwarn, "voice", "disconnected · %s%s%s", guild, v->fault ? " · " : "", v->fault ? v->fault : "");
  p->lost = true;
  p->lost_ms = e->ms;
 }
 p->ready = v->ready;
}
static void addevent(json *b, const char *type, const deckevent *e) {
 const plr *who = e->who;
 trackref track = who->track->view;
 track.position_ms = e->position_ms;
 add(b, "{\"op\":\"event\",\"type\":\"%s\",\"guildId\":\"%s\",\"instance\":%" PRIu64 ",\"track\":", type, who->guild, who->trackgen);
 writetrack(b, &track, (strview){}, false, who->userdata);
}
static double level(float value) { return round(fmin((double)value, 1) * 1000) / 1000; }
static void addvalues(json *b, const char *key, const float *values, size_t n) {
 add(b, "\"%s\":[", key);
 for(size_t i = 0; i < n; ++i) add(b, "%s%g", i ? "," : "", level(values[i]));
 add(b, "]");
}
static void addlevels(json *b, const deckevent *e) {
 const metersnap *m = &e->levels;
 add(b,
     "{\"op\":\"event\",\"type\":\"AudioLevelsEvent\",\"guildId\":\"%s\",\"position\":%" PRId64
     ",\"rms\":{\"left\":%g,\"right\":%g},\"peak\":{\"left\":%g,\"right\":%g},\"envelope\":{",
     e->who->guild, e->position_ms, level(m->rms[0]), level(m->rms[1]), level(m->samplepeak[0]), level(m->samplepeak[1]));
 addvalues(b, "left", m->envelope[0], envbins);
 add(b, ",");
 addvalues(b, "right", m->envelope[1], envbins);
 add(b, "},\"bands\":{\"hz\":[125,250,500,1000,2000,4000,8000,12000],");
 addvalues(b, "left", m->freqprobes[0], meterbands);
 add(b, ",");
 addvalues(b, "right", m->freqprobes[1], meterbands);
 add(b, "}}");
}
static const char *howbad(const deckevent *e) {
 if(e->fromvoice || e->code == nosource || e->code == badmedia) return "suspicious";
 return e->code == baddecode || e->code == badencode || e->code == nomemory ? "fault" : "common";
}
static void onstate(Service *s, player *p, const deckevent *e, bool current, int64_t now) {
 const plr *who = e->who;
 plr *live = p->now;
 const bool wired = live && live->voicegen == who->voicegen;
 if(e->kind == voiceevent) {
  if(!wired) return;
  logvoice(p, e);
  if(!e->status.ready && voicedead(e->status.closecode)) {
   json b = {};
   add(&b, "{\"op\":\"event\",\"type\":\"WebSocketClosedEvent\",\"guildId\":\"%s\",\"code\":%u,\"reason\":\"%s\",\"byRemote\":true}", who->guild, (unsigned)e->status.closecode,
       voicewhy(e->status.closecode));
   deliver(s, p->owner, &b);
  }
 }
 if(e->kind == seekev && who->seek_ms && who->seekgen > p->sought) {
  p->sought = who->seekgen;
  metrictime(metricseek, now - who->seek_ms);
 }
 if(e->kind == updateplayer) p->sentat = e->sentat;
 if(e->kind != seekev && wired) live->status = e->status;
 if(current && e->kind == updateplayer) live->playing = e->playing;
 if(current) live->position_ms = e->position_ms;
 pushstate(s, p, p->sentat);
}
static void onevent(Service *s, player *p, const deckevent *e, int64_t now) {
 static const char *const reasons[] = {[endfinished] = "finished", [endreplaced] = "replaced", [endstopped] = "stopped", [endfailed] = "loadFailed"};
 const plr *who = e->who;
 plr *live = p->now;
 const bool current = live && live->track && live->trackgen == who->trackgen;
 json b = {};
 switch(e->kind) {
 case trackstart:
  if(current) live->started = true;
  p->sentat = e->sentat;
  if(who->srcrev > p->played) {
   p->played = who->srcrev;
   metricplay(metricsrc(who->track->view.sourcename));
   if(who->play_ms) metrictime(metricfirst, now - who->play_ms);
  }
  if(e->ms >= 2000) logtrack(logwarn, "slow start", who, nullptr, e->ms);
  else logtrack(loginfo, "started", who, nullptr, 0);
  addevent(&b, "TrackStartEvent", e);
  add(&b, "}");
  break;
 case trackend:
  if(e->reason == endfinished && live && live->track && live->srcrev == who->srcrev && live->seekgen != who->seekgen) return;
  if(current) {
   plrtrack(live, nullptr, (strview){}, (strview){});
   p->advance = e->reason == endfinished && live->next.size;
  }
  metricend(e->reason);
  if(e->reason != endfailed) logtrack(loginfo, "ended", who, e->reason == endfinished ? "" : reasons[e->reason], 0);
  addevent(&b, "TrackEndEvent", e);
  add(&b, ",\"reason\":\"%s\"}", reasons[e->reason]);
  break;
 case trackerror:
  metricfault(e->fromvoice, e->code);
  if(!who->track) return;
  logtrack(logerror, "failed", who, e->why, 0);
  addevent(&b, "TrackExceptionEvent", e);
  add(&b, ",\"exception\":{\"message\":");
  quote(&b, textfrom(e->why));
  add(&b, ",\"severity\":\"%s\",\"cause\":\"%s error code %u\"}}", howbad(e), e->fromvoice ? "voice" : "pipe", e->code);
  break;
 case trackstuck:
  logtrack(logwarn, "stuck", who, "no audio for 10s", 0);
  addevent(&b, "TrackStuckEvent", e);
  add(&b, ",\"thresholdMs\":10000}");
  break;
 case levelev:
  if(!current || !live->audiolevels || !p->owner->connection) return;
  addlevels(&b, e);
  break;
 default: onstate(s, p, e, current, now); return;
 }
 deliver(s, p->owner, &b);
}
void playerstick(Service *s, int64_t now) {
 atomic_store_explicit(&s->events, false, memory_order_release);
 for(player **at = &s->players; *at;) {
  player *p = *at;
  const bool over = !p->deck || deckdone(p->deck);
  if(p->deck && p->now) deckstuck(p->deck, now);
  for(deckevent *e = p->deck ? deckevents(p->deck) : nullptr; e;) {
   deckevent *next = e->next;
   if(p->owner) onevent(s, p, e, now);
   plrfree(e->who);
   free(e);
   e = next;
  }
  if(p->advance) advance(s, p, now);
  if(p->now || !over) {
   at = &p->next;
   continue;
  }
  *at = p->next;
  deckfree(p->deck);
  free(p);
 }
}
