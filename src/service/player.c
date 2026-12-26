// SPDX-License-Identifier: Apache-2.0
#include "service/service.h"
typedef struct field {
 const char *name;
 uz at;
 double min, max;
 float normal;
} field;
#define is(member) offsetof(fltset, member)
static const field fields[nflt][9]= {
[lowflt]= {{"smoothing", is(smoothing), .normal= 20}},
[verbflt]= {{"mix", is(reverb.mix), 0, 1, .25f}, {"decay", is(reverb.decay), .1, 10, 1.5f}, {"damping", is(reverb.damping), 0, 1, .5f}},
[mixflt]= {{"leftToLeft", is(channelmix.ll), 0, 1, 1},
           {"leftToRight", is(channelmix.lr), 0, 1, 0},
           {"rightToLeft", is(channelmix.rl), 0, 1, 0},
           {"rightToRight", is(channelmix.rr), 0, 1, 1}},
[rotflt]= {{"rotationHz", is(rotation), .normal= 0}},
[distflt]= {{"sinOffset", is(distortion.sinoffset), .normal= 0},
            {"sinScale", is(distortion.sinscale), .normal= 1},
            {"cosOffset", is(distortion.cosoffset), .normal= 0},
            {"cosScale", is(distortion.cosscale), .normal= 1},
            {"tanOffset", is(distortion.tanoffset), .normal= 0},
            {"tanScale", is(distortion.tanscale), .normal= 1},
            {"offset", is(distortion.offset), .normal= 0},
            {"scale", is(distortion.scale), .normal= 1}},
[vibflt]= {{"frequency", is(vibrato.frequency), 0, 14, 2}, {"depth", is(vibrato.depth), 0, 1, .5f}},
[tremflt]= {{"frequency", is(tremolo.frequency), .normal= 2}, {"depth", is(tremolo.depth), 0, 1, .5f}},
[timeflt]= {{"speed", is(timescale.speed), .normal= 1}, {"pitch", is(timescale.pitch), .normal= 1}, {"rate", is(timescale.rate), .normal= 1}},
};
static float *slot(const fltset *v, const field *f) { return (float *)((char *)(uptr)v + f->at); }
static bool number(const jval *value, double min, double max, float *out) {
 const double n= jnum(value);
 const bool ok= jisnum(value) && (min >= max ? fabs(n) < 1e38 : n >= min && n <= max);
 if(ok) *out= (float)n;
 return ok;
}
static fltset fltnone(void) {
 fltset v= {};
 for(uz id= 0; id < nflt; ++id)
  for(const field *f= fields[id]; f->name; ++f) *slot(&v, f)= f->normal;
 return v;
}
static const char *readflt(const jval *filters, unsigned allowed, fltset *out) {
 static const char bad[]= "invalid filters";
 *out= fltnone();
 if(!jisobj(filters)) return bad;
 for(uz id= 0; id < nflt; ++id) {
  const jval *value= jget(filters, fltnames[id]);
  jval *entry;
  uz i, n;
  if(value && !(allowed & 1U << id)) return "player patch sets a disabled filter";
  if(!value || jisnull(value)) continue;
  if(id == eqflt ? !jisarr(value) : !jisobj(value)) return bad;
  jarreach(value, i, n, entry) {
   const jval *band= jget(entry, "band"), *gain= jget(entry, "gain");
   if(!jisuint(band) || juintv(band) >= eqbands || (gain && !number(gain, -0.25, 1, &out->gains[juintv(band)]))) return bad;
  }
  for(const field *f= fields[id]; f->name; ++f) {
   const jval *given= jget(value, f->name);
   if(given && !number(given, f->min, f->max, slot(out, f))) return bad;
  }
  out->present|= 1U << id;
 }
 if(out->reverb.mix <= 0) out->present&= ~(1U << verbflt);
 const fxtime t= out->timescale;
 const float step= t.pitch * t.rate, tempo= t.speed / t.pitch;
 const bool moving= out->vibrato.frequency > 0 && out->tremolo.frequency > 0;
 return moving && t.speed > 0 && t.pitch > 0 && step >= .25f && step <= 4 && tempo >= .25f && tempo <= 4 ? nullptr : bad;
}
void addflt(json *b, const fltset *v) {
 const char *comma= "";
 add(b, "{");
 for(uz id= 0; id < nflt; ++id) {
  const char *inner= "";
  if(!(v->present & 1U << id)) continue;
  add(b, "%s\"%s\":%s", comma, fltnames[id], id == eqflt ? "[" : "{");
  for(uz i= 0; id == eqflt && i < eqbands; ++i) {
   if(v->gains[i] == 0) continue;
   add(b, "%s{\"band\":%zu,\"gain\":%.9g}", inner, i, (double)v->gains[i]);
   inner= ",";
  }
  for(const field *f= fields[id]; f->name; ++f) {
   add(b, "%s\"%s\":%.9g", inner, f->name, (double)*slot(v, f));
   inner= ",";
  }
  add(b, id == eqflt ? "]" : "}");
  comma= ",";
 }
 add(b, "}");
}
player *plrfind(Service *s, const sess *c, strview guild) {
 player *p= s->players;
 while(p && (p->owner != c || !p->now || !textis(guild, p->now->guild))) p= p->next;
 return p;
}
void plrdrop(player *p, bool announce) {
 plrfree(p->now);
 p->now= nullptr;
 lrcfree(p->lyrics);
 p->lyrics= nullptr;
 deckstop(p->deck, announce);
}
static void addstate(json *b, const plr *p, i64 at) {
 add(b, "{\"connected\":%s,\"ready\":%s,\"encrypting\":%s,\"ping\":%ld,\"position\":%ld,\"time\":%ld", yes(p->status.ready), yes(p->status.ready), yes(p->status.waitdave),
     p->status.pingms, p->posms, at);
}
void addplr(json *b, const plr *p) {
 const vstate *v= p->voice ? p->voice : &(const vstate){};
 add(b, "{\"filters\":");
 addflt(b, &p->filters);
 add(b, ",\"guildId\":\"%s\",\"paused\":%s,\"audioLevels\":%s,\"state\":", p->guild, yes(p->paused), yes(p->audiolevels));
 addstate(b, p, wallms());
 add(b, "},\"track\":");
 if(p->track) {
  trackref track= p->track->view;
  track.posms= p->posms;
  puttrack(b, &track, (strview){}, true, p->userdata);
 } else {
  add(b, "null");
 }
 add(b, ",\"voice\":{\"channelId\":");
 if(p->voice) quote(b, v->channel);
 else add(b, "null");
 pair(b, "endpoint", v->endpoint);
 pair(b, "sessionId", v->session);
 pair(b, "token", v->token);
 add(b, "},\"volume\":%d}", p->volume);
}
static void pushstate(Service *s, const player *p, i64 sentat, i64 at) {
 const plr *now= p->now;
 if(!now || !p->owner || !p->owner->connid) return;
 json b= {};
 add(&b, "{\"op\":\"playerUpdate\",\"guildId\":\"%s\",\"state\":", now->guild);
 addstate(&b, now, at);
 if(sentat) {
  const double rate= now->paused || !now->playing ? 0 : now->filters.present & 1U << timeflt ? (double)now->filters.timescale.speed * (double)now->filters.timescale.rate : 1;
  add(&b, ",\"sentAt\":%ld,\"rate\":%.9g", sentat, rate);
 }
 add(&b, "}}");
 deliver(s, p->owner, &b);
}
player *plrcommit(Service *s, sess *c, player *p, plr *next) {
 if(!p) {
  p= calloc(1, sizeof(*p));
  p->next= s->players;
  p->owner= c;
  s->players= p;
 }
 if(!p->now || p->now->vgen != next->vgen) p->ready= false;
 plrfree(p->now);
 p->now= next;
 pushstate(s, p, 0, wallms());
 if(p->deck) decksync(p->deck, plrclone(next));
 else if(next->voice || next->track) p->deck= decknew(s, textfrom(c->user), plrclone(next));
 return p;
}
static bool ranged(jval *root, const char *key, int min, int max, int *out) {
 jval *value= jget(root, key);
 if(!value) return true;
 *out= jinti(value);
 return jisint(value) && *out >= min && *out <= max;
}
static bool flag(jval *root, const char *key, bool *out) {
 jval *value= jget(root, key);
 if(value) *out= jistrue(value);
 return !value || jisbool(value);
}
static bool settrack(plr *p, jval *track) {
 trackref *view= trackdec(jsonfield(track, "encoded"));
 defer free(view);
 if(view) plrtrack(p, view, jsonfield(track, "audioTrackId"));
 return view;
}
static const char *apply(const Service *s, plr *p, jval *root, bool keep, i64 now) {
 static const char bad[]= "invalid player patch";
 jval *track= jget(root, "track"), *encoded= jget(track, "encoded"), *voice= jget(root, "voice");
 jval *position= jget(root, "position"), *end= jget(root, "endTime"), *userdata= jget(track, "userData"), *filters= jget(root, "filters");
 const bool halt= jisnull(track) || jisnull(encoded), swap= halt || encoded, waspaused= p->paused;
 if(!ranged(root, "volume", 0, 1000, &p->volume) || !ranged(root, "bitrate", 32000, opusbps, &p->bitrate) || !ranged(root, "filterRamp", 0, 1000, &p->fltfade) ||
    !ranged(root, "seekRamp", 0, 1000, &p->seekfade) || !ranged(root, "pauseRamp", 0, 1000, &p->pausefade) || !flag(root, "audioLevels", &p->audiolevels))
  return bad;
 const char *error= filters ? readflt(filters, s->config->filters, &p->filters) : nullptr;
 if(error) return error;
 if(voice) {
  const vstate state= {
  .token= jsonfield(voice, "token"), .session= jsonfield(voice, "sessionId"), .endpoint= jsonfield(voice, "endpoint"), .channel= jsonfield(voice, "channelId")};
  if(!jisnull(voice) && (!state.token.size || !state.session.size || !state.endpoint.size || !state.channel.size)) return bad;
  plrvoice(p, jisnull(voice) ? nullptr : &state);
 }
 if(swap && keep && p->track) return nullptr;
 if(halt) {
  plrtrack(p, nullptr, (strview){});
  p->paused= false;
 } else if(swap && !settrack(p, track)) {
  return bad;
 }
 if(!flag(root, "paused", &p->paused)) return bad;
 p->pausegen+= p->paused != waspaused;
 if(jisobj(userdata) && p->track) {
  textfree(p->userdata);
  p->userdata= jwrite(userdata);
 }
 if(p->track && end) p->endms= jintv(end);
 if(position && (p->track || !swap)) {
  const trackref *t= p->track ? &p->track->view : nullptr;
  const i64 at= jintv(position);
  if(!jisint(position) || at < 0 || (t ? (!t->seekable && (at || !swap)) || (t->lenms > 0 && at > t->lenms) : at > 0)) return "position is outside the track";
  if(t) {
   ++p->seekgen;
   p->seekto= p->posms= at;
   p->seekms= now;
  }
 }
 return nullptr;
}
const char *plrpatch(Service *s, sess *c, player **at, strview guild, jdoc *doc, bool keep) {
 defer jfree(doc);
 jval *root= jroot(doc);
 const i64 now= monoms();
 const plr *old= *at ? (*at)->now : nullptr;
 plr fresh= {.volume= 100, .fltfade= -1, .seekfade= -1, .pausefade= -1, .status.pingms= -1, .filters= fltnone()};
 textcopyz(fresh.guild, guild);
 plr *next= plrclone(old ? old : &fresh);
 const char *error= jisobj(root) ? apply(s, next, root, keep, now) : "invalid player patch";
 if(error) {
  plrfree(next);
  return error;
 }
 const trackdata *before= old ? old->track : nullptr;
 const bool swapped= next->track != before, rewired= jget(root, "voice"), sought= next->seekgen != (old ? old->seekgen : 0);
 if(swapped || (before && (rewired || sought))) {
  next->trackgen= ++s->trackgens;
  next->playing= false;
 }
 if(rewired) next->vgen= ++s->vgens;
 if(swapped) {
  next->srcrev= next->trackgen;
  next->playms= next->paused ? 0 : now;
 }
 *at= plrcommit(s, c, *at, next);
 return nullptr;
}
static void logtrack(loglevel level, const char *action, const plr *p, const char *detail, i64 ms) {
 const trackref *t= &p->track->view;
 const strview text= detail ? textfrom(detail) : t->srcname;
 logline(level, "player", "%s · %s · %.*s%s%.*s%s%s", action, p->guild, (int)t->title.size, t->title.data, text.size ? " · " : "", (int)text.size, text.data, ms ? " · " : "",
         ms ? logms(ms).text : "");
}
static void logvoice(player *p, const deckevent *e) {
 const vstatus *v= &e->status;
 const char *guild= e->who->guild;
 if(v->ready && !p->ready) {
  if(p->lostms) logline(loginfo, "voice", "resumed · %s · %s", guild, logms(e->ms - p->lostms).text);
  p->lostms= 0;
 } else if(!v->ready && (p->ready || vdead(v->closecode))) {
  metdrop();
  if(v->closecode)
   logline(logwarn, "voice", "disconnected · %s · %u %s · %s", guild, (unsigned)v->closecode, vwhy(v->closecode), vdead(v->closecode) ? "waiting for bot" : "reconnecting");
  else logline(logwarn, "voice", "disconnected · %s%s%s", guild, v->fault ? " · " : "", v->fault ? v->fault : "");
  p->lostms= e->ms;
 }
 p->ready= v->ready;
}
static void addevent(json *b, const char *type, const deckevent *e) {
 const plr *who= e->who;
 trackref track= who->track->view;
 track.posms= e->posms;
 add(b, "{\"op\":\"event\",\"type\":\"%s\",\"guildId\":\"%s\",\"instance\":%lu,\"track\":", type, who->guild, who->trackgen);
 puttrack(b, &track, (strview){}, false, who->userdata);
}
static double level(float value) { return round(fmin((double)value, 1) * 1000) / 1000; }
static void addvalues(json *b, const char *key, const float *values, uz n) {
 add(b, "\"%s\":[", key);
 for(uz i= 0; i < n; ++i) add(b, "%s%g", i ? "," : "", level(values[i]));
 add(b, "]");
}
static void addlevels(json *b, const deckevent *e) {
 const metersnap *m= &e->levels;
 add(b, "{\"op\":\"event\",\"type\":\"AudioLevelsEvent\",\"guildId\":\"%s\",\"position\":%ld,\"rms\":{\"left\":%g,\"right\":%g},\"peak\":{\"left\":%g,\"right\":%g},\"envelope\":{",
     e->who->guild, e->posms, level(m->rms[0]), level(m->rms[1]), level(m->maxpeak[0]), level(m->maxpeak[1]));
 addvalues(b, "left", m->envelope[0], envbins);
 add(b, ",");
 addvalues(b, "right", m->envelope[1], envbins);
 add(b, "},\"bands\":{\"hz\":[125,250,500,1000,2000,4000,8000,12000],");
 addvalues(b, "left", m->probes[0], bandcount);
 add(b, ",");
 addvalues(b, "right", m->probes[1], bandcount);
 add(b, "}}");
}
static const char *howbad(const deckevent *e) { return e->code == nosource || e->code == badmedia ? "suspicious" : "common"; }
static void onstate(Service *s, player *p, const deckevent *e, bool current, i64 now) {
 const plr *who= e->who;
 plr *live= p->now;
 const bool wired= live && live->vgen == who->vgen;
 if(e->kind == vevent) {
  if(!wired) return;
  logvoice(p, e);
  if(!e->status.ready && vdead(e->status.closecode)) {
   json b= {};
   add(&b, "{\"op\":\"event\",\"type\":\"WebSocketClosedEvent\",\"guildId\":\"%s\",\"code\":%u,\"reason\":\"%s\",\"byRemote\":true}", who->guild, (unsigned)e->status.closecode,
       vwhy(e->status.closecode));
   deliver(s, p->owner, &b);
  }
 }
 if(e->kind == seekev) mettime(metseek, now - who->seekms);
 if(e->kind == plrupdate) p->sentat= e->sentat;
 if(e->kind != seekev && wired) live->status= e->status;
 if(current && e->kind == plrupdate) live->playing= e->playing;
 if(current) live->posms= e->posms;
 pushstate(s, p, p->sentat, e->kind == plrupdate ? e->sentat : wallms());
}
static void onevent(Service *s, player *p, const deckevent *e, i64 now) {
 static const char *const reasons[]= {[enddone]= "finished", [endswap]= "replaced", [endstop]= "stopped", [endfailed]= "loadFailed"};
 const plr *who= e->who;
 plr *live= p->now;
 const bool current= live && live->track && live->trackgen == who->trackgen;
 json b= {};
 switch(e->kind) {
 case trackon:
  if(current) live->started= true;
  p->sentat= e->sentat;
  if(who->srcrev > p->played) {
   p->played= who->srcrev;
   metplay(who->track->view.srcname);
   if(who->playms) mettime(metfirst, now - who->playms);
  }
  if(e->ms >= 2000) logtrack(logwarn, "slow start", who, nullptr, e->ms);
  else logtrack(loginfo, "started", who, nullptr, 0);
  addevent(&b, "TrackStartEvent", e);
  add(&b, "}");
  break;
 case trackend:
  if(e->reason == enddone && live && live->track && live->srcrev == who->srcrev && live->seekgen != who->seekgen) return;
  if(current) plrtrack(live, nullptr, (strview){});
  metend(e->reason);
  if(e->reason != endfailed) logtrack(loginfo, "ended", who, e->reason == enddone ? "" : reasons[e->reason], 0);
  addevent(&b, "TrackEndEvent", e);
  add(&b, ",\"reason\":\"%s\"}", reasons[e->reason]);
  break;
 case trackbad:
  metfault(e->code);
  logtrack(logerror, "failed", who, e->why, 0);
  addevent(&b, "TrackExceptionEvent", e);
  add(&b, ",\"exception\":{\"message\":");
  quote(&b, textfrom(e->why));
  add(&b, ",\"severity\":\"%s\",\"cause\":\"pipe error code %u\"}}", howbad(e), e->code);
  break;
 case trackjam:
  logtrack(logwarn, "stuck", who, "no audio for 10s", 0);
  addevent(&b, "TrackStuckEvent", e);
  add(&b, ",\"thresholdMs\":10000}");
  break;
 case levelev:
  if(!current || !live->audiolevels || !p->owner->connid) return;
  addlevels(&b, e);
  break;
 default: onstate(s, p, e, current, now); return;
 }
 deliver(s, p->owner, &b);
}
void plrstick(Service *s, i64 now) {
 astore(&s->events, false, rel);
 for(player **at= &s->players; *at;) {
  player *p= *at;
  const bool over= !p->deck || deckdone(p->deck);
  if(p->deck && p->now) deckstuck(p->deck, now);
  for(deckevent *e= p->deck ? deckevs(p->deck) : nullptr; e;) {
   deckevent *next= e->next;
   if(p->owner) onevent(s, p, e, now);
   plrfree(e->who);
   free(e);
   e= next;
  }
  if(p->now || !over) {
   at= &p->next;
   continue;
  }
  *at= p->next;
  deckfree(p->deck);
  free(p);
 }
}
