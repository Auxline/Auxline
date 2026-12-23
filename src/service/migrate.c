// SPDX-License-Identifier: Apache-2.0
#include "../protocol/filters.h"
#include "clock.h"
#include "service.h"
#include "webcurl.h"
#include <stdio.h>
typedef struct migration {
 job job;
 Service *service;
 wsreply *reply;
 enum phase { staging, pausing, detaching, starting } phase;
 bool busy, ok;
 webconn *conn;
 weburl url;
 json body;
 char session[33], guild[21], target[64], node[256], password[1040];
 uint64_t rev, voicegen, seekgen;
 int64_t until, position;
} migration;
static bool stopping(const void *s) { return atomic_load_explicit(&((const Service *)s)->stopping, memory_order_relaxed); }
static unsigned remote(migration *m, bool patch, httpreply **out, int64_t until) {
 const strview password = textfrom(m->password);
 const webreq req = {.url = &m->url,
                     .method = patch ? "PATCH" : "GET",
                     .fields = "Content-Type: application/json\r\n",
                     .lines = &password,
                     .count = 1,
                     .body = patch ? jsonview(&m->body) : (strview){}};
 const webcheck check = {.stop = stopping, .ctx = m->service};
 if(webask(&m->conn, &req, &check, until, until) != wcheaders) return 0;
 return webbody(m->conn, &check, out) == wcdone ? m->conn->head.status : 0;
}
static bool playing(const httpreply *reply, int64_t from) {
 yyjson_doc *doc = yyjson_read((const char *)reply->data, reply->size, 0);
 yyjson_val *root = yyjson_doc_get_root(doc), *state = yyjson_obj_get(root, "state");
 const bool ok = yyjson_is_obj(yyjson_obj_get(root, "track")) && yyjson_get_bool(yyjson_obj_get(state, "ready")) && yyjson_get_sint(yyjson_obj_get(state, "position")) > from;
 yyjson_doc_free(doc);
 return ok;
}
static void work(job *j) {
 migration *m = (migration *)j;
 const int64_t until = mono_ms() + 8000;
 const bool stage = m->phase == staging;
 httpreply *reply = nullptr;
 unsigned code = stage ? remote(m, false, &reply, until) : 404;
 replyfree(reply);
 reply = nullptr;
 code = code == 404 ? remote(m, true, &reply, until) : 0;
 replyfree(reply);
 m->ok = stage && code == 200;
 while(!stage && code == 200 && !m->ok && mono_ms() < until) {
  thrd_sleep(&(struct timespec){.tv_nsec = 250'000'000}, nullptr);
  reply = nullptr;
  code = remote(m, false, &reply, until);
  m->ok = code == 200 && playing(reply, m->position);
  replyfree(reply);
 }
 webpark(&m->conn);
}
static void done(job *j) { ((migration *)j)->busy = false; }
static void launch(migration *m, enum phase phase) {
 m->phase = phase;
 m->busy = true;
 jobadd(m->service, &m->job);
}
void migrateend(Service *s, unsigned status, const char *text) {
 migration *m = s->migration;
 if(!m) return;
 s->migration = nullptr;
 replysend(m->reply, status, "application/json", textfrom(text));
 httpfree(m->conn);
 free(m->body.data);
 free(m);
}
static void addsettings(json *b, const plr *p) {
 add(b, "{\"track\":{\"encoded\":");
 quote(b, p->track->encoded);
 if(p->track->dub.size) {
  add(b, ",\"audioTrackId\":");
  quote(b, p->track->dub);
 }
 if(p->userdata.size) {
  add(b, ",\"userData\":");
  raw(b, p->userdata);
 }
 add(b, "},\"paused\":true,\"volume\":%d,\"audioLevels\":%s", p->volume, yes(p->audiolevels));
 if(p->bitrate) add(b, ",\"bitrate\":%d", p->bitrate);
 if(p->filterfade >= 0) add(b, ",\"filterRamp\":%d", p->filterfade);
 if(p->seekfade >= 0) add(b, ",\"seekRamp\":%d", p->seekfade);
 if(p->pausefade >= 0) add(b, ",\"pauseRamp\":%d", p->pausefade);
 if(p->end_ms) add(b, ",\"endTime\":%" PRId64, p->end_ms);
 if(p->next.size) {
  add(b, ",\"nextTrack\":{\"encoded\":");
  quote(b, p->next);
  add(b, "}");
 }
 add(b, ",\"filters\":");
 addfilters(b, &p->filters);
 add(b, "}");
}
static void addstart(json *b, const plr *p) {
 add(b, "{\"paused\":false,\"position\":%" PRId64 ",\"voice\":{\"token\":", p->position_ms);
 quote(b, p->voice->token);
 add(b, ",\"endpoint\":");
 quote(b, p->voice->endpoint);
 add(b, ",\"sessionId\":");
 quote(b, p->voice->session);
 add(b, ",\"channelId\":");
 quote(b, p->voice->channel);
 add(b, "}}");
}
static bool change(Service *s, player *p, bool hangup) {
 plr *next = plrclone(p->now);
 if(!next) return false;
 if(hangup) {
  plrvoice(next, nullptr);
  next->voicegen = ++s->voicegens;
 } else {
  next->paused = true;
  ++next->pausegen;
 }
 return commitplayer(s, p->owner, p, next);
}
void migratetick(Service *s, int64_t now) {
 migration *m = s->migration;
 if(!m || m->busy) return;
 if(!m->ok && (m->phase == staging || m->phase == starting)) {
  migrateend(
  s, 502, m->phase == staging ? "{\"error\":\"destination rejected preparation, source unchanged\"}" : "{\"error\":\"destination did not confirm playback, source left paused\"}");
  return;
 }
 const sess *c = sessfind(s, textfrom(m->session));
 player *p = playerfind(s, c, textfrom(m->guild));
 const plr *live = p ? p->now : nullptr;
 const bool cut = m->phase == detaching || m->phase == starting;
 if(!live || !live->track || live->srcrev != m->rev || live->seekgen != m->seekgen || (cut ? live->voice != nullptr : !live->voice || live->voicegen != m->voicegen)) {
  migrateend(s, 409, "{\"error\":\"source player changed during migration\"}");
  return;
 }
 switch(m->phase) {
 case staging:
  m->phase = pausing;
  m->until = now + 3000;
  if(!change(s, p, false)) migrateend(s, 500, "{}");
  return;
 case pausing:
  if(live->playing && now < m->until) return;
  free(m->body.data);
  m->body = (json){};
  m->position = live->position_ms;
  m->phase = detaching;
  m->until = now + 3000;
  addstart(&m->body, live);
  if(live->playing || !change(s, p, true)) migrateend(s, 502, "{\"error\":\"could not disconnect source voice, source left paused\"}");
  return;
 case detaching:
  if(deckhangup(p->deck)) launch(m, starting);
  else if(now >= m->until) migrateend(s, 502, "{\"error\":\"could not disconnect source voice, source left paused\"}");
  return;
 case starting: break;
 }
 json b = {};
 add(&b, "{\"op\":\"event\",\"type\":\"PlayerMigratedEvent\",\"guildId\":\"%s\",\"node\":", m->guild);
 quote(&b, textfrom(m->node));
 add(&b, ",\"sessionId\":\"%s\"}", m->target);
 deliver(s, p->owner, &b);
 playerdrop(p, true);
 migrateend(s, 204, "");
}
bool migrating(const Service *s, const sess *c, strview guild) {
 const migration *m = s->migration;
 return m && !strcmp(m->session, c->id) && textis(guild, m->guild);
}
void migratego(Service *s, sess *c, strview guild, const wsreq *req, wsreply *reply) {
 const player *p = playerfind(s, c, guild);
 const plr *live = p ? p->now : nullptr;
 if(s->migration) {
  replyerror(reply, 409, "migration in progress", req->path);
  return;
 }
 if(!live || !live->track || !live->voice || live->paused || !live->playing || !live->track->view.seekable) {
  replyerror(reply, live ? 409 : 404, live ? "player must be playing a seekable track" : "player not found", req->path);
  return;
 }
 yyjson_doc *doc = yyjson_read(req->body.data, req->body.size, 0);
 yyjson_val *root = yyjson_doc_get_root(doc);
 const char *node = yyjson_get_str(yyjson_obj_get(root, "node")), *target = yyjson_get_str(yyjson_obj_get(root, "sessionId")),
            *password = yyjson_get_str(yyjson_obj_get(root, "password"));
 migration *m = node && target && password ? calloc(1, sizeof(*m)) : nullptr;
 if(!m || !urlparse(textfrom(node), &m->url)) {
  yyjson_doc_free(doc);
  free(m);
  replyerror(reply, 400, "expected a node, sessionId and password", req->path);
  return;
 }
 snprintf(m->node, sizeof(m->node), "%s", node);
 snprintf(m->target, sizeof(m->target), "%s", target);
 snprintf(m->password, sizeof(m->password), "Authorization: %s", password);
 yyjson_doc_free(doc);
 snprintf(m->url.target, sizeof(m->url.target), "%.3s/sessions/%s/players/%s", req->path.data, m->target, live->guild);
 memcpy(m->session, c->id, sizeof(c->id));
 memcpy(m->guild, live->guild, sizeof(m->guild));
 m->job = (job){.work = work, .done = done};
 m->service = s;
 m->reply = reply;
 m->rev = live->srcrev;
 m->voicegen = live->voicegen;
 m->seekgen = live->seekgen;
 addsettings(&m->body, live);
 s->migration = m;
 launch(m, staging);
}
