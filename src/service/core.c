// SPDX-License-Identifier: Apache-2.0
#include "service/service.h"
static httpreply *github(const char *url, const char *type) {
 const strview accept= textfrom(type);
 const fetchreq q= {.url= textfrom(url), .headers= &accept, .nheads= 1};
 httpreply *body;
 long code;
 const char *why;
 grab(&q, &body, &code, &why);
 if(code == 200) return body;
 replyfree(body);
 return nullptr;
}
static void newdev(char told[8]) {
 httpreply *body= github("https://api.github.com/repos/Auxline/Auxline/commits/dev", "Accept: application/vnd.github.sha");
 if(!body) return;
 const strview latest= replytext(body);
 const bool fresh= !begins(latest, gitrev) && !begins(latest, *told ? told : gitrev);
 if(fresh) memcpy(told, latest.data, 7);
 replyfree(body);
 if(fresh) logline(logwarn, "server", "update available · \x1b]8;;https://github.com/Auxline/Auxline/compare/%s...%s\x1b\\%.7s → %s\x1b]8;;\x1b\\", gitrev, told, gitrev, told);
}
static void newtag(unsigned long told[3]) {
 httpreply *body= github("https://api.github.com/repos/Auxline/Auxline/releases/latest", "Accept: application/vnd.github+json");
 if(!body) return;
 jdoc *doc= jsontake(body);
 unsigned long latest[3];
 const char *tag= jstrv(jget(jroot(doc), "tag_name"));
 for(uz i= 0, at= 1; i < 3; ++i) {
  const uz n= strspn(tag + at, "0123456789");
  asciiuint(tag + at, n, 10, u64max, (u64 *)&latest[i]);
  at+= n + 1;
 }
 jfree(doc);
 const unsigned long now[3]= {vernum};
 uz part= 0;
 while(part < 2 && latest[part] == now[part]) ++part;
 if(latest[part] <= now[part] || !memcmp(latest, told, sizeof(latest))) return;
 memcpy(told, latest, sizeof(latest));
 logline(logwarn, "server", "update available · \x1b]8;;https://github.com/Auxline/Auxline/releases/tag/v%lu.%lu.%lu\x1b\\%s → %lu.%lu.%lu\x1b]8;;\x1b\\", latest[0], latest[1],
         latest[2], appver, latest[0], latest[1], latest[2]);
}
static int check(void *) {
 static char told[8];
 static unsigned long toldtag[3];
 if(relflag) newtag(toldtag);
 else newdev(told);
 return 0;
}
static void uptick(i64 now) {
 static i64 next;
 thrd thread;
 if(now < next) return;
 next= now + 1'800'000;
 thnew(&thread, check, nullptr);
 thfree(thread);
}
bool idvalid(strview id) {
 u64 value;
 return asciiuint(id.data, id.size, 10, u64max, &value) && value;
}
bool querytext(strview query, const char *key, char *out, uz cap, strview *value) {
 value->data= out;
 return urldecode(param(query, key), out, cap, &value->size, true) && value->size;
}
void replybad(wsreply *reply, unsigned status, const char *message, strview path) {
 json b= {};
 add(&b, "{\"timestamp\":%ld,\"status\":%u,\"error\":\"%s\",\"message\":\"%s\",\"path\":", wallms(), status, reasonof(status), message);
 quote(&b, path);
 add(&b, "}");
 replysend(reply, status, "application/json", jsonview(&b));
 free(b.data);
}
void replyjson(wsreply *reply, json *b) {
 replysend(reply, 200, "application/json", jsonview(b));
 free(b->data);
}
static uz count(const Service *s, uz *players, uz *playing) {
 uz sessions= 0;
 *players= *playing= 0;
 for(const player *p= s->players; p; p= p->next) {
  if(!p->now) continue;
  ++*players;
  *playing+= p->now->playing && !p->now->paused && p->now->status.ready;
 }
 for(const sess *c= s->sessions; c; c= c->next) ++sessions;
 return sessions;
}
void addstats(Service *s, json *b, bool event) {
 const statssnap t= statstick();
 uz players, playing;
 count(s, &players, &playing);
 i64 decks= 0, sent= 0, lost= 0;
 for(const player *p= s->players; p; p= p->next) {
  u64 frames, nulled;
  if(!p->deck || !deckmin(p->deck, &frames, &nulled)) continue;
  sent+= (i64)frames;
  lost+= (i64)nulled;
  ++decks;
 }
 add(b,
     "{%s\"players\":%zu,\"playingPlayers\":%zu,\"uptime\":%ld,\"memory\":{\"free\":%lu,\"used\":%lu,\"allocated\":%lu,\"reservable\":%lu},\"cpu\":{\"cores\":%d,\"systemLoad\":%."
     "9g,\"lavalinkLoad\":%.9g},\"frameStats\":",
     event ? "\"op\":\"stats\"," : "", players, playing, t.upms, t.free, t.used, t.allocated, t.resv, t.cores, t.sysload, t.cpuload);
 if(decks) add(b, "{\"sent\":%ld,\"nulled\":%ld,\"deficit\":%ld}}", sent / decks, lost / decks, (3000 * decks - sent - lost) / decks);
 else add(b, "null}");
}
static void onmetrics(Service *s, wsreply *reply) {
 const statssnap t= statstick();
 uz players, playing;
 const uz sessions= count(s, &players, &playing);
 const pkttotals voice= vtotals();
 json b= {};
 add(&b,
     "# TYPE auxline_players gauge\nauxline_players %zu\n"
     "# TYPE auxline_players_playing gauge\nauxline_players_playing %zu\n"
     "# TYPE auxline_sessions gauge\nauxline_sessions %zu\n"
     "# TYPE auxline_process_cpu_ratio gauge\nauxline_process_cpu_ratio %.9g\n"
     "# TYPE auxline_memory_bytes gauge\n"
     "auxline_memory_bytes{state=\"free\"} %lu\nauxline_memory_bytes{state=\"used\"} %lu\n"
     "auxline_memory_bytes{state=\"allocated\"} %lu\nauxline_memory_bytes{state=\"reservable\"} %lu\n"
     "# TYPE auxline_voice_packets_total counter\n"
     "auxline_voice_packets_total{result=\"sent\"} %lu\nauxline_voice_packets_total{result=\"lost\"} %lu\n",
     players, playing, sessions, t.cpuload, t.free, t.used, t.allocated, t.resv, voice.sent, voice.lost);
 putmet(&b);
 replysend(reply, 200, "text/plain; version=0.0.4; charset=utf-8", jsonview(&b));
 free(b.data);
}
static void list(json *b, const char *key, const strview *names, uz n) {
 add(b, "\"%s\":[", key);
 for(uz i= 0; i < n; ++i) add(b, "%s\"%.*s\"", i ? "," : "", (int)names[i].size, names[i].data);
 add(b, "]");
}
static void oninfo(Service *s, wsreply *reply) {
 strview filters[nflt], sources[srcslen];
 const strview features[]= {textfrom("audioLevels"), textfrom("health"), textfrom("lyrics")};
 uz on= 0;
 for(uz i= 0; i < nflt; ++i)
  if(s->config->filters & 1U << i) filters[on++]= textfrom(fltnames[i]);
 json b= {};
 add(&b,
     "{\"version\":{\"semver\":\"" appver "\",\"major\":%lu,\"minor\":%lu,\"patch\":%lu,\"preRelease\":null,\"build\":null},\"buildTime\":%llu,\"git\":{\"branch\":\"" gitbranch
     "\",\"commit\":\"" gitrev "\",\"commitTime\":0},\"jvm\":\"not-applicable\",\"lavaplayer\":\"not-applicable\",\"plugins\":[],",
     vernum, buildms);
 list(&b, "sourceManagers", sources, catnames(sources));
 add(&b, ",");
 list(&b, "filters", filters, on);
 add(&b, ",\"auxline\":{");
 list(&b, "features", features, s->config->lyrics ? 3 : 2);
 add(&b, "}}");
 replyjson(reply, &b);
}
static void onhealth(Service *s, wsreply *reply) {
 uz players, playing, decks= 0, retiring= 0;
 const uz sessions= count(s, &players, &playing);
 for(const player *p= s->players; p; p= p->next)
  if(p->deck) ++*(p->now ? &decks : &retiring);
 mlock(&s->lock);
 const uz workers= s->threads, active= s->active, queued= s->queued;
 munlock(&s->lock);
 json b= {};
 add(&b,
     "{\"status\":\"ok\",\"sessions\":%zu,\"players\":%zu,\"playingPlayers\":%zu,\"voiceEnabled\":true,\"opusBitrate\":%u,\"playbackWorkers\":{\"active\":%zu,\"retiring\":%zu},"
     "\"sourceResolver\":{\"workers\":%zu,\"active\":%zu,\"queued\":%zu,\"accepted\":%lu,\"rejected\":%lu,\"processed\":%lu,\"cancelledBeforeStart\":%lu}}",
     sessions, players, playing, s->config->bitrate, decks, retiring, workers, active, queued, s->accepted, s->rejected, s->processed, s->skipped);
 replyjson(reply, &b);
}
static bool adddec(json *b, strview encoded) {
 trackref *track= trackdec(encoded);
 if(track) puttrack(b, track, encoded, false, (strview){});
 free(track);
 return track;
}
static void ondecode(const wsreq *req, wsreply *reply) {
 char text[16384];
 strview encoded;
 json b= {};
 if(querytext(req->query, "encodedTrack", text, sizeof(text), &encoded) && adddec(&b, encoded)) replyjson(reply, &b);
 else replybad(reply, 400, "missing or invalid encodedTrack", req->path);
}
static void decodeall(const wsreq *req, wsreply *reply) {
 jdoc *doc= jsonbody(req->body);
 jval *root= jroot(doc), *item;
 bool ok= jisarr(root);
 json b= {};
 uz i, n;
 add(&b, "[");
 jarreach(root, i, n, item) {
  if(i) add(&b, ",");
  ok= ok && adddec(&b, jsontext(item));
 }
 add(&b, "]");
 jfree(doc);
 if(ok) {
  replyjson(reply, &b);
  return;
 }
 free(b.data);
 replybad(reply, 400, "invalid encoded track", req->path);
}
static void onsession(sess *c, const wsreq *req, wsreply *reply) {
 jdoc *doc= jsonbody(req->body);
 jval *root= jroot(doc), *resuming= jget(root, "resuming"), *timeout= jget(root, "timeout");
 const bool ok= jisobj(root) && (!resuming || jisbool(resuming)) && (!timeout || jisuint(timeout));
 if(ok && resuming) c->resuming= jistrue(resuming);
 if(ok && timeout) c->waits= jintv(timeout);
 jfree(doc);
 if(!ok) {
  replybad(reply, 400, "invalid session settings", req->path);
  return;
 }
 json b= {};
 add(&b, "{\"resuming\":%s,\"timeout\":%ld}", yes(c->resuming), c->waits);
 replyjson(reply, &b);
}
static void onplayers(const Service *s, const sess *c, wsreply *reply) {
 json b= {};
 add(&b, "[");
 for(const player *p= s->players; p; p= p->next) {
  if(p->owner != c || !p->now) continue;
  if(b.size > 1) add(&b, ",");
  addplr(&b, p->now);
 }
 add(&b, "]");
 replyjson(reply, &b);
}
static void onplayer(Service *s, sess *c, strview guild, strview tail, const wsreq *req, wsreply *reply) {
 const bool get= textis(req->method, "GET"), patch= textis(req->method, "PATCH"), post= textis(req->method, "POST"), remove= textis(req->method, "DELETE");
 if(aload(&s->events, acq)) plrstick(s, monoms());
 player *p= plrfind(s, c, guild);
 if(post && textis(tail, "migrate")) {
  miggo(s, c, guild, req, reply);
  return;
 }
 if(!tail.size && (patch || remove) && migbusy(s, c, guild)) {
  replybad(reply, 409, "player migration in progress", req->path);
  return;
 }
 if(!tail.size && patch) {
  char text[8];
  strview keep= {};
  querytext(req->query, "noReplace", text, sizeof(text), &keep);
  const char *error= plrpatch(s, c, &p, guild, jsonbody(req->body), textis(keep, "true"));
  if(error) {
   replybad(reply, 400, error, req->path);
   return;
  }
 }
 if(!tail.size && (get || patch) && p) {
  json b= {};
  addplr(&b, p->now);
  replyjson(reply, &b);
 } else if(!tail.size && remove) {
  if(p) plrdrop(p, true);
  replysend(reply, 204, nullptr, (strview){});
 } else if(p && s->config->lyrics && textis(tail, "lyrics/subscribe") && (post || remove)) {
  lrcsub(s, p, post);
  replysend(reply, 204, "application/json", (strview){});
 } else {
  replybad(reply, 404, "player not found", req->path);
 }
}
void svchttp(Service *s, const wsreq *req, wsreply *reply) {
 strview path= req->path;
 const bool get= textis(req->method, "GET");
 if(get && textis(path, "/version")) {
  replysend(reply, 200, "text/plain; charset=utf-8", textfrom(appver));
  return;
 }
 if(!req->known) {
  replybad(reply, 401, "invalid authorization", req->path);
  return;
 }
 if(get && textis(path, "/metrics")) onmetrics(s, reply);
 else if(!texttake(&path, "/v4/")) replybad(reply, 404, "unknown route", req->path);
 else if(get && textis(path, "auxline/health")) onhealth(s, reply);
 else if(get && textis(path, "info")) oninfo(s, reply);
 else if(get && textis(path, "decodetrack")) ondecode(req, reply);
 else if(get && textis(path, "loadtracks")) onload(s, req, reply);
 else if(get && s->config->lyrics && textis(path, "lyrics")) lrcload(s, req, reply);
 else if(get && textis(path, "stats")) {
  json b= {};
  addstats(s, &b, false);
  replyjson(reply, &b);
 } else if(textis(req->method, "POST") && textis(path, "decodetracks")) decodeall(req, reply);
 else if(texttake(&path, "sessions/")) {
  sess *c= sessfind(s, textsplit(&path, '/'));
  const strview players= textsplit(&path, '/'), guild= textsplit(&path, '/');
  if(!c) replybad(reply, 404, "session not found", req->path);
  else if(!players.size && textis(req->method, "PATCH")) onsession(c, req, reply);
  else if(get && !guild.size && textis(players, "players")) onplayers(s, c, reply);
  else if(idvalid(guild) && textis(players, "players")) onplayer(s, c, guild, path, req, reply);
  else replybad(reply, 404, "unknown route", req->path);
 } else replybad(reply, 404, "unknown route", req->path);
}
void svcwake(Service *s) {
 if(!aswap(&s->events, true, acqrel)) wswake(s->server);
}
void svctick(Service *s) {
 const i64 now= monoms();
 sessprune(s, now);
 plrstick(s, now);
 jobsend(s);
 webclean();
 lrctick(s);
 migtick(s, now);
 sendstats(s, now);
 uptick(now);
 purge(now);
}
Service *svcnew(const config *config, const char **error) {
 static Service service;
 Service *s= &service;
 s->config= config;
 statstick();
 if(catinit(config, error)) {
  *error= "could not bind the port";
  s->server= servnew(config->host, config->port, config->password, s);
 }
 return s->server ? s : nullptr;
}
void svcfree(Service *s) {
 while(s->sessions) {
  sess *c= s->sessions;
  s->sessions= c->next;
  sessfree(s, c);
 }
 while(s->players) {
  plrstick(s, monoms());
  nap(&(struct timespec){.ns= 1'000'000}, nullptr);
 }
}
