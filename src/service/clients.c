// SPDX-License-Identifier: Apache-2.0
#include "service/service.h"
typedef struct held {
 struct held *next;
 json body;
} held;
sess *sessfind(Service *s, strview id) {
 sess *c= s->sessions;
 while(c && !textis(id, c->id)) c= c->next;
 return c;
}
static void release(Service *s, sess *c) {
 while(c->held) {
  held *h= c->held;
  c->held= h->next;
  if(c->connid) wssend(s->server, c->connid, jsonview(&h->body));
  free(h->body.data);
  free(h);
 }
 c->tail= &c->held;
}
void deliver(Service *s, sess *c, json *b) {
 if(c->connid) {
  wssend(s->server, c->connid, jsonview(b));
  free(b->data);
  return;
 }
 held *h= malloc(sizeof(*h));
 *h= (held){.body= *b};
 *c->tail= h;
 c->tail= &h->next;
}
void sessfree(Service *s, sess *c) {
 for(player *p= s->players; p; p= p->next)
  if(p->owner == c) {
   plrdrop(p, false);
   p->owner= nullptr;
  }
 c->connid= 0;
 release(s, c);
 free(c);
}
void sessprune(Service *s, i64 now) {
 for(sess **at= &s->sessions; *at;) {
  sess *c= *at;
  if(c->connid || (c->resuming && now < c->droppedms + c->waits * 1000)) {
   at= &c->next;
   continue;
  }
  uz players= 0;
  for(const player *p= s->players; p; p= p->next) players+= p->owner == c && p->now;
  if(c->resuming) logline(loginfo, "session", "expired · %.4s · %zu player%s removed", c->id, players, players == 1 ? "" : "s");
  *at= c->next;
  sessfree(s, c);
 }
}
unsigned servicews(const wsreq *req, const char **body) {
 *body= "{\"error\":\"Not Found\"}";
 if(!textis(req->path, "/v4/websocket")) return 404;
 *body= "{\"error\":\"Unauthorized\"}";
 if(!req->known) return 401;
 *body= "{\"error\":\"invalid user-id header\"}";
 return idvalid(httpfind(req->head, "User-Id")) ? 0 : 400;
}
static sess *join(Service *s, strview user) {
 u8 id[16];
 sess *c= malloc(sizeof(*c));
 *c= (sess){.next= s->sessions, .waits= 60, .tail= &c->held};
 getrandom(id, sizeof(id), 0);
 for(uz i= 0; i < sizeof(id); ++i) snprintf(c->id + i * 2, 3, "%02x", id[i]);
 textcopyz(c->user, user);
 s->sessions= c;
 return c;
}
void svcopen(Service *s, u64 id, const wsreq *req) {
 const strview user= httpfind(req->head, "User-Id"), client= httpfind(req->head, "Client-Name");
 sess *c= sessfind(s, httpfind(req->head, "Session-Id"));
 const bool resumed= c && textis(user, c->user);
 if(!resumed) c= join(s, user);
 c->connid= id;
 json b= {};
 add(&b, "{\"op\":\"ready\",\"resumed\":%s,\"sessionId\":\"%s\"}", yes(resumed), c->id);
 deliver(s, c, &b);
 release(s, c);
 b= (json){};
 addstats(s, &b, true);
 deliver(s, c, &b);
 logline(loginfo, "session", "%s · %.4s · bot %s%s%.*s", resumed ? "resumed" : "connected", c->id, c->user, client.size ? " · " : "", (int)client.size, client.data);
}
void svcend(Service *s, u64 id) {
 sess *c= s->sessions;
 while(c && c->connid != id) c= c->next;
 if(!c) return;
 c->connid= 0;
 c->droppedms= monoms();
 if(c->resuming) logline(loginfo, "session", "disconnected · %.4s · resumable %lds", c->id, c->waits);
 else logline(loginfo, "session", "disconnected · %.4s", c->id);
}
void sendstats(Service *s, i64 now) {
 if(now < s->nextstats) return;
 s->nextstats= now + 60000;
 json b= {};
 addstats(s, &b, true);
 for(const sess *c= s->sessions; c; c= c->next)
  if(c->connid) wssend(s->server, c->connid, jsonview(&b));
 free(b.data);
}
