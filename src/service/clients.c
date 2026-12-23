// SPDX-License-Identifier: Apache-2.0
#include "clock.h"
#include "log.h"
#include "service.h"
#include "webcurl.h"
#include <openssl/rand.h>
#include <stdio.h>
typedef struct held {
 struct held *next;
 json body;
} held;
sess *sessfind(Service *s, strview id) {
 sess *c = s->sessions;
 while(c && !textis(id, c->id)) c = c->next;
 return c;
}
static void release(Service *s, sess *c) {
 while(c->held) {
  held *h = c->held;
  c->held = h->next;
  if(c->connection) wssend(s->server, c->connection, jsonview(&h->body));
  free(h->body.data);
  free(h);
 }
 c->tail = &c->held;
}
void deliver(Service *s, sess *c, json *b) {
 held *h = c->connection ? nullptr : malloc(sizeof(*h));
 if(c->connection) wssend(s->server, c->connection, jsonview(b));
 if(!h) {
  free(b->data);
  return;
 }
 *h = (held){.body = *b};
 *c->tail = h;
 c->tail = &h->next;
}
void sessfree(Service *s, sess *c) {
 for(player *p = s->players; p; p = p->next)
  if(p->owner == c) {
   playerdrop(p, false);
   p->owner = nullptr;
  }
 c->connection = 0;
 release(s, c);
 free(c);
}
void sessprune(Service *s, int64_t now) {
 for(sess **at = &s->sessions; *at;) {
  sess *c = *at;
  if(c->connection || (c->resuming && now < c->dropped_ms + c->timeout_s * 1000)) {
   at = &c->next;
   continue;
  }
  size_t players = 0;
  for(const player *p = s->players; p; p = p->next) players += p->owner == c && p->now;
  if(c->resuming) logline(loginfo, "session", "expired · %.4s · %zu player%s removed", c->id, players, players == 1 ? "" : "s");
  *at = c->next;
  sessfree(s, c);
 }
}
unsigned servicews(Service *s, const wsreq *req, const char **body) {
 strview path = req->path;
 *body = "{\"error\":\"Not Found\"}";
 if(!texttake(&path, "/v1/") && !(lavalink && texttake(&path, "/v4/"))) return 404;
 if(!textis(path, "websocket")) return 404;
 *body = "{\"error\":\"Unauthorized\"}";
 if(!textis(httpfind(req->head, "Authorization"), s->config->password)) return 401;
 *body = "{\"error\":\"invalid user-id header\"}";
 return idvalid(httpfind(req->head, "User-Id")) ? 0 : 400;
}
static sess *join(Service *s, strview user) {
 uint8_t id[16];
 sess *c = malloc(sizeof(*c));
 if(!c) return nullptr;
 *c = (sess){.next = s->sessions, .timeout_s = 60, .tail = &c->held};
 RAND_bytes(id, sizeof(id));
 for(size_t i = 0; i < sizeof(id); ++i) snprintf(c->id + i * 2, 3, "%02x", id[i]);
 textcopyz(c->user, user);
 s->sessions = c;
 return c;
}
uint16_t serviceopen(Service *s, uint64_t id, const wsreq *req) {
 const int64_t now = mono_ms();
 const strview user = httpfind(req->head, "User-Id"), client = httpfind(req->head, "Client-Name");
 sessprune(s, now);
 sess *c = sessfind(s, httpfind(req->head, "Session-Id"));
 const bool resumed = c && !c->connection && textis(user, c->user);
 if(!resumed) c = join(s, user);
 if(!c) return 1011;
 c->connection = id;
 c->v1 = textstarts(req->path, "/v1/");
 json b = {};
 add(&b, "{\"op\":\"ready\",\"resumed\":%s,\"sessionId\":\"%s\"}", yes(resumed), c->id);
 wssend(s->server, id, jsonview(&b));
 free(b.data);
 release(s, c);
 if(!c->v1) {
  b = (json){};
  addstats(s, &b, false, true);
  wssend(s->server, id, jsonview(&b));
  free(b.data);
 }
 logline(loginfo, "session", "%s · %.4s · bot %s%s%.*s", resumed ? "resumed" : "connected", c->id, c->user, client.size ? " · " : "", (int)client.size, client.data);
 return 0;
}
void serviceend(Service *s, uint64_t id) {
 sess *c = s->sessions;
 while(c && c->connection != id) c = c->next;
 if(!c) return;
 c->connection = 0;
 c->dropped_ms = mono_ms();
 if(c->resuming) logline(loginfo, "session", "disconnected · %.4s · resumable %" PRId64 "s", c->id, c->timeout_s);
 else logline(loginfo, "session", "disconnected · %.4s", c->id);
}
void sendstats(Service *s, int64_t now) {
 if(now < s->nextstats) return;
 s->nextstats = now + 60000;
 json b = {};
 addstats(s, &b, false, true);
 for(const sess *c = s->sessions; c; c = c->next)
  if(c->connection && !c->v1) wssend(s->server, c->connection, jsonview(&b));
 free(b.data);
}
