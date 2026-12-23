// SPDX-License-Identifier: Apache-2.0
#include "../ascii.h"
#include "../protocol/encoded.h"
#include "clock.h"
#include "fxnames.h"
#include "form.h"
#include "status.h"
#include "json.h"
#include "log.h"
#include "metrics.h"
#include "service.h"
#include "../media/fetch/catalog.h"
#include "voice.h"
#include "webcurl.h"
bool idvalid(strview id) {
 uint64_t value;
 return asciiuint(id.data, id.size, 10, UINT64_MAX, &value) && value;
}
bool querytext(strview query, const char *key, char *out, size_t cap, strview *value) {
 while(query.size) {
  strview raw = textsplit(&query, '&');
  if(!textis(textsplit(&raw, '='), key)) continue;
  value->data = out;
  return urldecode(raw, out, cap, &value->size, true) && value->size;
 }
 return false;
}
void replyerror(wsreply *reply, unsigned status, const char *message, strview path) {
 json b = {};
 if(status < 500 && status != 404) logline(logdebug, "http", "rejected · %u · %.*s · %s", status, (int)path.size, path.data, message);
 add(&b, "{\"timestamp\":%" PRId64 ",\"status\":%u,\"error\":\"%s\",\"message\":\"%s\",\"path\":", wall_ms(), status, httpreason(status), message);
 quote(&b, path);
 add(&b, "}");
 replysend(reply, status, "application/json", jsonview(&b));
 free(b.data);
}
void replyjson(wsreply *reply, json *b) {
 replysend(reply, b->data ? 200 : 500, "application/json", jsonview(b));
 free(b->data);
}
static void count(const Service *s, size_t *players, size_t *playing) {
 *players = *playing = 0;
 for(const player *p = s->players; p; p = p->next) {
  if(!p->now) continue;
  ++*players;
  *playing += p->now->playing && !p->now->paused && p->now->status.ready;
 }
}
void addstats(Service *s, json *b, bool v1, bool event) {
 const statssnap t = statssample();
 size_t players, playing;
 count(s, &players, &playing);
 int64_t decks = 0, sent = 0, lost = 0;
 for(const player *p = s->players; p; p = p->next) {
  uint64_t frames, nulled;
  if(!p->deck || !deckminute(p->deck, &frames, &nulled)) continue;
  sent += (int64_t)frames;
  lost += (int64_t)nulled;
  ++decks;
 }
 add(b,
     "{%s\"players\":%zu,\"playingPlayers\":%zu,\"uptime\":%" PRId64 ",\"memory\":{\"free\":%" PRIu64 ",\"used\":%" PRIu64 ",\"allocated\":%" PRIu64 ",\"reservable\":%" PRIu64
     "},\"cpu\":{\"cores\":%d,\"systemLoad\":%.9g,\"%s\":%.9g},\"frameStats\":",
     event ? "\"op\":\"stats\"," : "", players, playing, t.uptime_ms, t.free, t.used, t.allocated, t.reservable, t.cores, t.sysload, v1 ? "processLoad" : "lavalinkLoad",
     t.cpuload);
 if(decks) add(b, "{\"sent\":%" PRId64 ",\"nulled\":%" PRId64 ",\"deficit\":%" PRId64 "}}", sent / decks, lost / decks, (3000 * decks - sent - lost) / decks);
 else add(b, "null}");
}
static void onmetrics(Service *s, wsreply *reply) {
 const statssnap t = statssample();
 size_t players, playing;
 count(s, &players, &playing);
 const packettotals voice = voicetotals();
 size_t sessions = 0;
 for(const sess *c = s->sessions; c; c = c->next) ++sessions;
 json b = {};
 add(&b,
     "# TYPE auxline_players gauge\nauxline_players %zu\n"
     "# TYPE auxline_players_playing gauge\nauxline_players_playing %zu\n"
     "# TYPE auxline_sessions gauge\nauxline_sessions %zu\n"
     "# TYPE auxline_process_cpu_ratio gauge\nauxline_process_cpu_ratio %.9g\n"
     "# TYPE auxline_memory_bytes gauge\n"
     "auxline_memory_bytes{state=\"free\"} %" PRIu64 "\nauxline_memory_bytes{state=\"used\"} %" PRIu64 "\n"
     "auxline_memory_bytes{state=\"allocated\"} %" PRIu64 "\nauxline_memory_bytes{state=\"reservable\"} %" PRIu64 "\n"
     "# TYPE auxline_voice_packets_total counter\n"
     "auxline_voice_packets_total{result=\"sent\"} %" PRIu64 "\nauxline_voice_packets_total{result=\"lost\"} %" PRIu64 "\n",
     players, playing, sessions, t.cpuload, t.free, t.used, t.allocated, t.reservable, voice.sent, voice.lost);
 putmetrics(&b);
 replysend(reply, 200, "text/plain; version=0.0.4; charset=utf-8", jsonview(&b));
 free(b.data);
}
static void list(json *b, const char *key, const strview *names, size_t n) {
 add(b, "\"%s\":[", key);
 for(size_t i = 0; i < n; ++i) add(b, "%s\"%.*s\"", i ? "," : "", (int)names[i].size, names[i].data);
 add(b, "]");
}
static void oninfo(Service *s, bool v1, wsreply *reply) {
 strview filters[filtercount], sources[sourceslen + 1];
 const strview features[] = {textfrom("audioLevels"), textfrom("health"), textfrom("lyrics")};
 size_t on = 0;
 for(size_t i = 0; i < filtercount; ++i)
  if(s->config->filters & 1U << i) filters[on++] = textfrom(filternames[i]);
 json b = {};
 if(v1) add(&b, "{\"version\":\"" appver "\",\"git\":{\"branch\":\"" gitbranch "\",\"commit\":\"" git_rev "\"},");
 else
  add(&b,
      "{\"version\":{\"semver\":\"" appver "\",\"major\":%lu,\"minor\":%lu,\"patch\":%lu,\"preRelease\":null,\"build\":null},\"buildTime\":%llu,\"git\":{\"branch\":\"" gitbranch
      "\",\"commit\":\"" git_rev "\",\"commitTime\":%llu},\"jvm\":\"not-applicable\",\"lavaplayer\":\"not-applicable\",\"plugins\":[],",
      version_major, version_minor, version_patch, build_ms, commit_ms);
 list(&b, v1 ? "sources" : "sourceManagers", sources, catalognames(sources));
 add(&b, ",");
 list(&b, "filters", filters, on);
 add(&b, v1 ? "," : ",\"auxline\":{\"version\":1,");
 list(&b, "features", features, s->config->lyrics ? 3 : 2);
 add(&b, v1 ? "}" : "}}");
 replyjson(reply, &b);
}
static void onhealth(Service *s, wsreply *reply) {
 size_t players, playing, sessions = 0, decks = 0, retiring = 0;
 count(s, &players, &playing);
 for(const sess *c = s->sessions; c; c = c->next) ++sessions;
 for(const player *p = s->players; p; p = p->next)
  if(p->deck) ++*(p->now ? &decks : &retiring);
 mtx_lock(&s->lock);
 const size_t active = s->active, queued = s->queued;
 mtx_unlock(&s->lock);
 json b = {};
 add(&b,
     "{\"status\":\"ok\",\"sessions\":%zu,\"players\":%zu,\"playingPlayers\":%zu,\"voiceEnabled\":true,\"opusBitrate\":%u,\"playbackWorkers\":{\"active\":%zu,\"retiring\":%zu},"
     "\"sourceResolver\":{\"workers\":%zu,\"active\":%zu,\"queued\":%zu,\"accepted\":%" PRIu64 ",\"rejected\":%" PRIu64 ",\"processed\":%" PRIu64
     ",\"cancelledBeforeStart\":%" PRIu64 "}}",
     sessions, players, playing, s->config->opusbitrate, decks, retiring, _Countof(s->workers), active, queued, s->accepted, s->rejected, s->processed, s->skipped);
 replyjson(reply, &b);
}
static bool adddecoded(json *b, strview encoded) {
 trackref *track = trackdecode(encoded);
 if(track) writetrack(b, track, encoded, false, (strview){});
 free(track);
 return track;
}
static void ondecode(const wsreq *req, wsreply *reply) {
 char text[16384];
 strview encoded;
 json b = {};
 if(querytext(req->query, "encodedTrack", text, sizeof(text), &encoded) && adddecoded(&b, encoded)) replyjson(reply, &b);
 else replyerror(reply, 400, "missing or invalid encodedTrack", req->path);
}
static void decodeall(const wsreq *req, wsreply *reply) {
 yyjson_doc *doc = yyjson_read(req->body.data, req->body.size, 0);
 yyjson_val *root = yyjson_doc_get_root(doc), *item;
 bool ok = yyjson_is_arr(root);
 json b = {};
 size_t i, n;
 add(&b, "[");
 yyjson_arr_foreach(root, i, n, item) {
  if(i) add(&b, ",");
  ok = ok && adddecoded(&b, jsontext(item));
 }
 add(&b, "]");
 yyjson_doc_free(doc);
 if(ok) {
  replyjson(reply, &b);
  return;
 }
 free(b.data);
 replyerror(reply, 400, "invalid encoded track", req->path);
}
static void onsession(sess *c, const wsreq *req, wsreply *reply) {
 yyjson_doc *doc = yyjson_read(req->body.data, req->body.size, 0);
 yyjson_val *root = yyjson_doc_get_root(doc), *resuming = yyjson_obj_get(root, "resuming"), *timeout = yyjson_obj_get(root, "timeout");
 const bool ok = yyjson_is_obj(root) && (!resuming || yyjson_is_bool(resuming)) && (!timeout || (yyjson_is_uint(timeout) && yyjson_get_uint(timeout) <= INT64_MAX / 1000));
 if(ok && resuming) c->resuming = yyjson_get_bool(resuming);
 if(ok && timeout) c->timeout_s = yyjson_get_sint(timeout);
 yyjson_doc_free(doc);
 if(!ok) {
  replyerror(reply, 400, "invalid session settings", req->path);
  return;
 }
 json b = {};
 add(&b, "{\"resuming\":%s,\"timeout\":%" PRId64 "}", yes(c->resuming), c->timeout_s);
 replyjson(reply, &b);
}
static void onplayers(const Service *s, const sess *c, wsreply *reply) {
 json b = {};
 add(&b, "[");
 for(const player *p = s->players; p; p = p->next) {
  if(p->owner != c || !p->now) continue;
  if(b.size > 1) add(&b, ",");
  addplayer(&b, p->now);
 }
 add(&b, "]");
 replyjson(reply, &b);
}
static void onplayer(Service *s, sess *c, strview guild, strview tail, const wsreq *req, wsreply *reply) {
 const int64_t now = mono_ms();
 const bool get = textis(req->method, "GET"), patch = textis(req->method, "PATCH"), post = textis(req->method, "POST"), remove = textis(req->method, "DELETE");
 if(atomic_load_explicit(&s->events, memory_order_acquire)) playerstick(s, now);
 player *p = playerfind(s, c, guild);
 if(post && textis(tail, "migrate")) {
  migratego(s, c, guild, req, reply);
  return;
 }
 if(!tail.size && (patch || remove) && migrating(s, c, guild)) {
  replyerror(reply, 409, "player migration in progress", req->path);
  return;
 }
 if(!tail.size && patch) {
  char text[8];
  strview keep = {};
  querytext(req->query, "noReplace", text, sizeof(text), &keep);
  unsigned status = 500;
  const char *error = playerpatch(s, c, guild, req->body, textis(keep, "true"), &status);
  if(error) {
   replyerror(reply, status, error, req->path);
   return;
  }
  p = playerfind(s, c, guild);
 }
 if(!tail.size && (get || patch) && p) {
  json b = {};
  addplayer(&b, p->now);
  replyjson(reply, &b);
 } else if(!tail.size && remove) {
  if(p) playerdrop(p, true);
  replysend(reply, 204, nullptr, (strview){});
 } else if(p && s->config->lyrics && textis(tail, "lyrics/subscribe") && (post || remove)) {
  replysend(reply, lyricssub(s, p, post), "application/json", (strview){});
 } else {
  replyerror(reply, 404, "player not found", req->path);
 }
}
void servicehttp(Service *s, const wsreq *req, wsreply *reply) {
 strview path = req->path;
 const bool get = textis(req->method, "GET"), v1 = texttake(&path, "/v1/"), known = v1 || (lavalink && texttake(&path, "/v4/"));
 sessprune(s, mono_ms());
 if(lavalink && get && textis(path, "/version")) {
  replysend(reply, 200, "text/plain; charset=utf-8", textfrom(appver));
  return;
 }
 if(!textis(httpfind(req->head, "Authorization"), s->config->password)) {
  replyerror(reply, 401, "invalid authorization", req->path);
  return;
 }
 if(get && textis(path, "/metrics")) onmetrics(s, reply);
 else if(!known) replyerror(reply, 404, "unknown route", req->path);
 else if(get && textis(path, v1 ? "health" : "auxline/health")) onhealth(s, reply);
 else if(get && textis(path, "info")) oninfo(s, v1, reply);
 else if(get && textis(path, "decodetrack")) ondecode(req, reply);
 else if(get && textis(path, "loadtracks")) loadtracks(s, req, reply);
 else if(get && s->config->lyrics && textis(path, "lyrics")) lyricsload(s, req, reply);
 else if(get && textis(path, "stats")) {
  json b = {};
  addstats(s, &b, v1, false);
  replyjson(reply, &b);
 } else if(textis(req->method, "POST") && textis(path, "decodetracks")) decodeall(req, reply);
 else if(texttake(&path, "sessions/")) {
  sess *c = sessfind(s, textsplit(&path, '/'));
  const strview players = textsplit(&path, '/'), guild = textsplit(&path, '/');
  if(!c) replyerror(reply, 404, "session not found", req->path);
  else if(!players.size && textis(req->method, "PATCH")) onsession(c, req, reply);
  else if(get && !guild.size && textis(players, "players")) onplayers(s, c, reply);
  else if(idvalid(guild) && textis(players, "players")) onplayer(s, c, guild, path, req, reply);
  else replyerror(reply, 404, "unknown route", req->path);
 } else replyerror(reply, 404, "unknown route", req->path);
}
void servicewake(Service *s) {
 if(!atomic_exchange_explicit(&s->events, true, memory_order_acq_rel)) wswake(s->server);
}
void servicetick(Service *s) {
 const int64_t now = mono_ms();
 sessprune(s, now);
 playerstick(s, now);
 jobsfinish(s);
 lyricstick(s);
 migratetick(s, now);
 sendstats(s, now);
}
Service *servicenew(const config *config, const char **error) {
 Service *s = calloc(1, sizeof(*s));
 *error = "out of memory";
 if(!s) return nullptr;
 s->config = config;
 statssample();
 if(cataloginit(config, error)) {
  *error = "could not bind the port";
  s->server = servernew(config->host, config->port, s);
  if(s->server) return s;
 }
 servicefree(s);
 return nullptr;
}
void servicefree(Service *s) {
 if(!s) return;
 jobsstop(s);
 migrateend(s, 503, "{}");
 while(s->sessions) {
  sess *c = s->sessions;
  s->sessions = c->next;
  sessfree(s, c);
 }
 while(s->players) {
  playerstick(s, mono_ms());
  thrd_sleep(&(struct timespec){.tv_nsec = 1'000'000}, nullptr);
 }
 serverfree(s->server);
 free(s);
}
