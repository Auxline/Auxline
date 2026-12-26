// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "crypto.h"
#include "form.h"
#include "status.h"
#include "server.h"
#include "service/service.h"
#include "webcurl.h"
#include <stdatomic.h>
#include <stdio.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
typedef struct conn {
 struct conn *next;
 webconn *http;
 wslink *ws;
 wsreply *reply;
 httpreply body, out;
 size_t sent;
 uint64_t id;
 int64_t until, ping;
 bool io, gone, bye, known;
} conn;
struct wsreply {
 conn *conn;
 void (*abort)(void *data);
 void *data;
};
struct wsserver {
 struct Service *service;
 const char *password;
 conn *conns;
 int poller, listener, bell;
 atomic_bool stopping;
 uint64_t lastid;
};
static int64_t in(int64_t ms) { return monoms() + ms; }
static void respond(conn *c, unsigned status, const char *mime, strview body) {
 const bool bare = status == 204, head = textis(c->http->head.method, "HEAD");
 char text[256];
 size_t n = (size_t)snprintf(text, sizeof(text), "HTTP/1.1 %u %s\r\nConnection: %s\r\n", status, reasonof(status), c->http->keep ? "keep-alive" : "close");
 if(!bare) n += (size_t)snprintf(text + n, sizeof(text) - n, "Content-Type: %s\r\nContent-Length: %zu\r\n", mime, body.size);
 replyadd(&c->out, (strview){text, n});
 replyadd(&c->out, textfrom("\r\n"));
 if(!bare && !head) replyadd(&c->out, body);
 c->until = c->gone ? 0 : in(30'000);
}
void replysend(wsreply *reply, unsigned status, const char *mime, strview body) {
 conn *c = reply->conn;
 free(reply);
 if(!c) return;
 c->reply = nullptr;
 respond(c, status, mime, body);
}
void replyquit(wsreply *reply, void (*abort)(void *data), void *data) {
 reply->abort = abort;
 reply->data = data;
}
static void shut(conn *c, uint16_t code, const char *reason) {
 uint8_t frame[64];
 const size_t n = strlen(reason);
 writebe16(frame, code);
 memcpy(frame + 2, reason, n);
 wsput(c->ws, 8, frame, n + 2);
 c->ping = INT64_MAX;
 c->until = in(15'000);
}
static void upgrade(wsserver *s, conn *c, const wsreq *req) {
 const char *body;
 const unsigned status = servicews(req, &body);
 if(status) {
  c->http->keep = false;
  respond(c, status, "application/json", textfrom(body));
  return;
 }
 c->ws = wsopen(c->http);
 c->http = nullptr;
 c->ws->out = malloc(512);
 const strview key = httpfind(req->head, "Sec-WebSocket-Key");
 uint8_t sha[20], accept[32];
 sha1(sha, key.data, key.size, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", 36);
 base64enc(accept, sha, sizeof(sha));
 c->ws->outcap = 512;
 c->ws->tail = (size_t)snprintf((char *)c->ws->out, 512, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n%s\r\n",
                                (char *)accept, httphas(req->head, "Sec-WebSocket-Protocol", "lavalink") ? "Sec-WebSocket-Protocol: lavalink\r\n" : "");
 c->id = ++s->lastid;
 c->ping = in(30'000);
 c->until = INT64_MAX;
 svcopen(s->service, c->id, req);
}
static bool dispatch(wsserver *s, conn *c) {
 const webhead head = c->http->head;
 strview query = head.target;
 const strview raw = textsplit(&query, '?');
 char path[4096];
 size_t size;
 if(!urldecode(raw, path, sizeof(path), &size, false)) return false;
 const wsreq req = {.method = head.method, .path = {path, size}, .query = query, .body = &c->body, .head = &head, .known = c->known};
 if(httphas(&head, "Upgrade", "websocket")) return upgrade(s, c, &req), true;
 wsreply *reply = malloc(sizeof(*reply));
 *reply = (wsreply){.conn = c};
 c->reply = reply;
 c->until = INT64_MAX;
 svchttp(s->service, &req, reply);
 free(c->body.data);
 c->body = (httpreply){};
 return true;
}
static bool serve(wsserver *s, conn *c) {
 while(!c->ws) {
  while(c->sent < c->out.size) {
   size_t n;
   const webrc r = sockwrite(c->http->stream, c->out.data + c->sent, c->out.size - c->sent, &n);
   if(r != wcok) return r == wcwriting;
   c->sent += n;
   c->until = in(30'000);
  }
  if(c->sent) {
   if(!c->http->keep) return false;
   free(c->out.data);
   c->out = (httpreply){};
   c->sent = 0;
   httpnext(c->http);
  }
  if(c->reply) return !c->gone;
  if(!c->io) break;
  strview body;
  const webrc r = httpread(c->http, &body);
  if(r == wcreading) c->io = false;
  else c->until = in(30'000);
  if(r == wcheaders) c->http->keep &= c->known = textis(httpfind(&c->http->head, "Authorization"), s->password);
  if(r == wcbody) replyadd(&c->body, body);
  else if(r == wcdone || (r == wcheaders && !c->known) ? !dispatch(s, c) : r != wcheaders && r != wcreading) return false;
 }
 return true;
}
static bool talk(conn *c, int64_t now) {
 while(c->io && !c->bye) {
  uint8_t op;
  strview data;
  const webrc r = wsread(c->ws, &op, &data);
  if(r == wcreading) c->io = false;
  else if(r == wcclose) c->bye = true;
  else if(r != wcpong) {
   if(r != wcmessage) return false;
  } else if(!c->ws->closing) {
   c->ping = now + 30'000;
   c->until = INT64_MAX;
  }
 }
 if(now >= c->ping) {
  wsput(c->ws, 9, nullptr, 0);
  c->ping = INT64_MAX;
  c->until = now + 10'000;
 }
 const webrc r = wsflush(c->ws);
 return r == wcwriting || (r == wcok && !c->bye);
}
static void drop(wsserver *s, conn *c) {
 if(c->id) svcend(s->service, c->id);
 if(c->reply) {
  c->reply->conn = nullptr;
  if(c->reply->abort) c->reply->abort(c->reply->data);
 }
 httpfree(c->http);
 wsfree(c->ws);
 free(c->body.data);
 free(c->out.data);
 free(c);
}
static void watch(const wsserver *s, int fd, uint32_t events, void *data) { epoll_ctl(s->poller, EPOLL_CTL_ADD, fd, &(struct epoll_event){.events = events, .data.ptr = data}); }
static void greet(wsserver *s) {
 int fd;
 while((fd = accept4(s->listener, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC)) >= 0) {
  conn *c = malloc(sizeof(*c));
  *c = (conn){.next = s->conns, .http = httpopen(socknew(fd), true), .until = in(30'000), .ping = INT64_MAX};
  s->conns = c;
  watch(s, fd, EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLET, c);
 }
}
void wssend(wsserver *s, uint64_t id, strview text) {
 for(conn *c = s->conns; c; c = c->next)
  if(c->id == id) wsput(c->ws, 1, text.data, text.size);
}
void wswake(wsserver *s) { eventfd_write(s->bell, 1); }
void servstop(wsserver *s) {
 atomic_store_explicit(&s->stopping, true, memory_order_relaxed);
 wswake(s);
}
void servrun(wsserver *s) {
 int64_t tick = 0;
 for(bool stopping = false;;) {
  int64_t now = monoms();
  if(stopping && now >= tick) break;
  if(!stopping && atomic_load_explicit(&s->stopping, memory_order_relaxed)) {
   stopping = true;
   tick = now + 2000;
   epoll_ctl(s->poller, EPOLL_CTL_DEL, s->listener, nullptr);
   for(conn *c = s->conns; c; c = c->next)
    if(c->ws) shut(c, 1001, "server shutting down");
    else c->until = 0;
  } else if(!stopping && now >= tick) {
   svctick(s->service);
   tick = now + 250;
  }
  int64_t due = tick;
  now = monoms();
  for(conn **at = &s->conns; *at;) {
   conn *c = *at;
   if(now < c->until && (c->ws || serve(s, c)) && (!c->ws || talk(c, now))) {
    if(c->until < due) due = c->until;
    if(c->ping < due) due = c->ping;
    at = &c->next;
   } else {
    *at = c->next;
    drop(s, c);
   }
  }
  if(stopping && !s->conns) break;
  struct epoll_event events[64];
  const int n = epoll_wait(s->poller, events, _Countof(events), due > now ? (int)(due - now) : 0);
  for(int i = 0; i < n; ++i) {
   conn *c = events[i].data.ptr;
   if(!c) {
    eventfd_read(s->bell, &(eventfd_t){});
    if(!stopping) tick = 0;
   } else if(events[i].data.ptr == s) {
    greet(s);
   } else {
    c->io = true;
    c->gone |= events[i].events & (EPOLLRDHUP | EPOLLHUP | EPOLLERR);
   }
  }
 }
 while(s->conns) {
  conn *c = s->conns;
  s->conns = c->next;
  drop(s, c);
 }
}
wsserver *servnew(const char *host, unsigned port, const char *password, struct Service *service) {
 const int listener = listenon(host, port);
 if(listener < 0) return nullptr;
 static wsserver server;
 wsserver *s = &server;
 *s = (wsserver){.service = service, .password = password, .poller = epoll_create1(EPOLL_CLOEXEC), .listener = listener, .bell = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)};
 watch(s, listener, EPOLLIN, s);
 watch(s, s->bell, EPOLLIN, nullptr);
 return s;
}
void servfree(wsserver *s) {
 if(!s) return;
 close(s->listener);
 close(s->bell);
 close(s->poller);
}
