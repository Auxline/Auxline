// SPDX-License-Identifier: Apache-2.0
#include "net/net.h"
static void target(weburl *u, uz at, strview path) { textcopyz(u->target + at, textsplit(&path, '#')); }
static bool place(weburl *u, strview s) {
 uz end= 0;
 while(end < s.size && !strchr("/?#", s.data[end])) ++end;
 strview host= {s.data, end};
 const bool v6= texttake(&host, "[");
 const strview name= textsplit(&host, v6 ? ']' : ':');
 if(v6) texttake(&host, ":");
 u64 port= u->tls ? 443 : 80;
 if(name.size >= sizeof(u->host)) return false;
 asciiuint(host.data, host.size, 10, 65535, &port);
 textcopyz(u->host, name);
 u->port= (u16)port;
 *u->target= '/';
 target(u, end == s.size || s.data[end] != '/', (strview){s.data + end, s.size - end});
 return true;
}
bool urlparse(strview s, weburl *u) {
 u->net= 0;
 u->tls= takeci(&s, "https://");
 return (u->tls || takeci(&s, "http://")) && place(u, s);
}
bool urlhop(weburl *u, strview to) {
 if(!to.size) return false;
 if(startsci(to, "http://") || startsci(to, "https://")) return urlparse(to, u);
 if(texttake(&to, "//")) return place(u, to);
 uz at= *to.data == '/' ? 0 : strcspn(u->target, "?");
 if(*to.data != '?')
  while(at && u->target[at - 1] != '/') --at;
 target(u, at, to);
 return true;
}
static uz length(const weburl *u) { return offsetof(weburl, target) + strlen(u->target) + 1; }
weburl *urlkeep(weburl *old, const weburl *u) {
 weburl *kept= realloc(old, length(u));
 memcpy(kept, u, length(u));
 return kept;
}
weburl *urlnew(strview text) {
 weburl u;
 return urlparse(text, &u) ? urlkeep(nullptr, &u) : nullptr;
}
void urlcopy(weburl *u, const weburl *kept) { memcpy(u, kept, length(kept)); }
enum { heading, fixed, sizing, chunk, trailer, untileof, asking, done };
static bool field(strview *rest, strview *name, strview *value) {
 if(!rest->size) return false;
 strview line= textsplit(rest, '\n');
 *name= textsplit(&line, ':');
 *value= texttrim(line);
 return true;
}
strview httpfind(const webhead *h, const char *name) {
 for(strview rest= h->fields, key, value; field(&rest, &key, &value);)
  if(sameci(key, name)) return value;
 return (strview){};
}
bool httphas(const webhead *h, const char *name, const char *token) {
 for(strview rest= h->fields, key, value; field(&rest, &key, &value);)
  if(sameci(key, name))
   while(value.size)
    if(sameci(texttrim(textsplit(&value, ',')), token)) return true;
 return false;
}
webconn *httpopen(webstream *s, bool server) {
 webconn *c= calloc(1, sizeof(*c));
 c->stream= s;
 c->server= server;
 return c;
}
void httpfree(webconn *c) {
 if(!c) return;
 sockfree(c->stream);
 free(c->buf);
 free(c);
}
static void reserve(webconn *c, uz size) {
 if(size > c->cap) c->buf= growarray(c->buf, &c->cap, size, 4096, 1);
}
void httpnext(webconn *c) {
 c->len-= c->pos;
 memmove(c->buf, c->buf + c->pos, c->len);
 c->pos= 0;
 c->state= heading;
 c->ahead= false;
}
static void parse(webconn *c, strview rest) {
 webhead *h= &c->head;
 *h= (webhead){};
 strview line= textsplit(&rest, '\n'), version= textsplit(&line, ' ');
 h->fields= rest;
 if(c->server) {
  h->method= version;
  h->target= textsplit(&line, ' ');
  version= texttrim(line);
 } else {
  const strview code= texttrim(textsplit(&line, ' '));
  u64 status= 0;
  asciiuint(code.data, code.size, 10, 999, &status);
  h->status= (unsigned)status;
 }
 h->chunked= httphas(h, "Transfer-Encoding", "chunked");
 const strview length= httpfind(h, "Content-Length");
 const bool sized= length.size && !h->chunked;
 if(sized) asciiuint(length.data, length.size, 10, u64max, &h->length);
 c->left= h->length;
 c->keep= textis(version, "HTTP/1.1") ? !httphas(h, "Connection", "close") : httphas(h, "Connection", "keep-alive");
 if(!c->server && (h->status < 200 || h->status == 204 || h->status == 304)) c->state= done;
 else if(h->chunked) c->state= sizing;
 else if(sized || c->server) c->state= c->left ? fixed : done;
 else {
  c->state= untileof;
  c->keep= false;
 }
}
static webrc fill(webconn *c) {
 if(c->state != heading) c->pos= c->len= c->start;
 else reserve(c, c->len + 1);
 uz n;
 const webrc r= sockread(c->stream, c->buf + c->len, c->cap - c->len, &n);
 if(r == wcok) c->len+= n;
 return r;
}
webrc httpread(webconn *c, strview *body) {
 while(c->state != done) {
  const char *at= (const char *)c->buf + c->pos;
  uz n= c->len - c->pos;
  if(c->state == asking) {
   if(n) {
    const webrc r= sockwrite(c->stream, at, n, &n);
    if(r != wcok) return r;
    c->pos+= n;
   } else {
    c->pos= c->len= 0;
    c->state= heading;
   }
   continue;
  }
  const char *end= n && c->state == heading ? memmem(at, n, "\r\n\r\n", 4) : nullptr;
  if(end) {
   const uz from= c->pos;
   n= (uz)(end - at) + 4;
   c->start= c->pos= from + n;
   reserve(c, c->start + 2048);
   parse(c, (strview){(const char *)c->buf + from, n - 2});
   if(c->server || c->head.status >= 200 || c->head.status == 101) return wcheaders;
   c->state= heading;
  } else if(!n || c->state == heading) {
   const webrc r= fill(c);
   if(r == wceof && c->state == untileof) c->state= done;
   else if(r != wcok) return r;
  } else if(c->state == sizing || c->state == trailer) {
   ++c->pos;
   if(*at == '\r') continue;
   if(*at != '\n') {
    const int digit= asciihex((unsigned char)*at);
    c->line= true;
    c->ext|= digit < 0;
    if(!c->ext && c->state == sizing) c->left= c->left << 4 | (unsigned)digit;
    continue;
   }
   if(c->state == trailer) c->state= c->line ? trailer : done;
   else if(c->line) c->state= c->left ? chunk : trailer;
   c->line= c->ext= false;
  } else {
   if(c->state != untileof) {
    if(n > c->left) n= c->left;
    c->left-= n;
    if(!c->left) c->state= c->state == fixed ? done : sizing;
   }
   c->pos+= n;
   *body= (strview){at, n};
   return wcbody;
  }
 }
 return wcdone;
}
[[gnu::format(printf, 2, 3)]] static void print(webconn *c, const char *format, ...) {
 for(;;) {
  vlist args;
  vstart(args, format);
  const uz n= (uz)vsnprintf((char *)c->buf + c->len, c->cap - c->len, format, args);
  vend(args);
  if(n < c->cap - c->len) {
   c->len+= n;
   return;
  }
  reserve(c, c->len + n + 1);
 }
}
static void ask(webconn *c, const webreq *q) {
 const weburl *u= q->url;
 const bool v6= strchr(u->host, ':');
 c->state= asking;
 c->pos= c->len= 0;
 print(c, "%s %s HTTP/1.1\r\nHost: %s%s%s", q->method, u->target, v6 ? "[" : "", u->host, v6 ? "]" : "");
 if(u->port != (u->tls ? 443 : 80)) print(c, ":%u", (unsigned)u->port);
 print(c, "\r\n%s", q->fields);
 for(uz i= 0; i < q->count; ++i) print(c, "%.*s\r\n", (int)q->lines[i].size, q->lines[i].data);
 if(*q->method != 'G') print(c, "Content-Length: %zu\r\n", q->body.size);
 print(c, "\r\n%.*s", (int)q->body.size, q->body.data);
}
thread_local void (*onwait)(bool);
void waiting(bool on) {
 if(onwait) onwait(on);
}
static bool ready(int fd, short events) {
 waiting(true);
 const int n= poll(&(struct pollfd){.fd= fd, .events= events}, 1, 50);
 waiting(false);
 return n > 0;
}
static bool over(const webcheck *check, i64 until) { return (check && check->stop(check->ctx)) || monoms() >= until; }
webrc webstep(webconn *c, const webcheck *check, i64 until, strview *body) {
 while(!over(check, until)) {
  const webrc r= httpread(c, body);
  if(r != wcreading && r != wcwriting) return r;
  ready(c->stream->fd, r == wcreading ? POLLIN : POLLOUT);
 }
 return wctimeout;
}
void replyroom(httpreply *r, uz more) {
 if(r->cap - r->size < more) r->data= growarray(r->data, &r->cap, r->size + more, more > 4096 ? more : 4096, 1);
}
void replyadd(httpreply *r, strview data) {
 replyroom(r, data.size);
 memcpy(r->data + r->size, data.data, data.size);
 r->size+= data.size;
}
void replyfree(httpreply *r) {
 if(!r) return;
 free(r->data);
 free(r);
}
webrc webbody(webconn *c, const webcheck *check, httpreply **out) {
 httpreply *r= calloc(1, sizeof(*r));
 webrc rc= wcbody;
 replyroom(r, c->head.length);
 while(rc == wcbody) {
  strview body= {};
  rc= webstep(c, check, monoms() + 8000, &body);
  replyadd(r, body);
 }
 if(rc == wcdone) *out= r;
 else replyfree(r);
 return rc;
}
struct webdial {
 _Atomic int refs;
 int bell;
 bool ws;
 abool done;
 i64 until;
 webconn *conn;
 weburl url;
};
static void hangup(webdial *d) {
 if(asub(&d->refs, 1, acqrel) > 1) return;
 httpfree(d->conn);
 close(d->bell);
 free(d);
}
static int dialer(void *context) {
 webdial *d= context;
 webstream *s= sockdial(&d->url, d->until);
 if(s) d->conn= httpopen(s, false);
 if(d->conn && d->ws) {
  const webreq q= {
  .url= &d->url, .method= "GET", .fields= "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"};
  strview body;
  ask(d->conn, &q);
  if(webstep(d->conn, nullptr, d->until, &body) != wcheaders || d->conn->head.status != 101) {
   httpfree(d->conn);
   d->conn= nullptr;
  }
 }
 astore(&d->done, true, rel);
 evwrite(d->bell, 1);
 hangup(d);
 return 0;
}
webdial *dialstart(const weburl *url, i64 until, bool ws) {
 webdial *d= malloc(sizeof(*d));
 *d= (webdial){.refs= 2, .bell= eventfd(0, efdexec | efdnb), .ws= ws, .until= until, .url= *url};
 thrd thread;
 thnew(&thread, dialer, d);
 thfree(thread);
 return d;
}
int dialfd(const webdial *d) { return d->bell; }
webconn *dialtake(webdial *d) {
 webconn *c= nullptr;
 if(aload(&d->done, acq)) {
  c= d->conn;
  d->conn= nullptr;
 }
 hangup(d);
 return c;
}
static mutex lock;
static webconn *idle;
static webrc spend(webconn *c) {
 strview body;
 webrc r= wcbody;
 while(r == wcbody || r == wcheaders) {
  if(c->state == done && c->ahead) httpnext(c);
  r= httpread(c, &body);
 }
 if(r != wcdone) return r;
 if(!c->keep) return wcbroken;
 free(c->buf);
 c->buf= nullptr;
 c->cap= 0;
 return r;
}
static webconn *take(const weburl *u) {
 mlock(&lock);
 webconn **at= &idle, *c;
 while((c= *at) && (c->net != u->net || c->port != u->port || c->tls != u->tls || strcmp(c->host, u->host) || spend(c) != wcdone)) at= &c->next;
 if(c) *at= c->next;
 munlock(&lock);
 return c;
}
void webpark(webconn **conn) {
 webconn *c= *conn;
 *conn= nullptr;
 const webrc r= c ? spend(c) : wcbroken;
 if(r != wcdone && r != wcreading) return httpfree(c);
 mlock(&lock);
 c->parked= monoms();
 c->next= idle;
 idle= c;
 munlock(&lock);
}
void webclean(void) {
 mlock(&lock);
 for(webconn **at= &idle, *c; (c= *at);)
  if(monoms() - c->parked < (spend(c) == wcdone ? 300000 : 2000)) at= &c->next;
  else {
   *at= c->next;
   httpfree(c);
  }
 munlock(&lock);
}
webrc webask(webconn **conn, const webreq *q, const webcheck *check, i64 dialby, i64 until) {
 webpark(conn);
 *conn= take(q->url);
 for(;;) {
  const bool reused= *conn;
  if(!reused) {
   webdial *d= dialstart(q->url, dialby, false);
   while(!over(check, dialby) && !ready(d->bell, POLLIN)) {}
   webconn *c= *conn= dialtake(d);
   if(!c) return wcbroken;
   c->net= q->url->net;
   c->port= q->url->port;
   c->tls= q->url->tls;
   memcpy(c->host, q->url->host, sizeof(c->host));
  }
  strview body;
  ask(*conn, q);
  const webrc r= webstep(*conn, check, until, &body);
  if(r == wcheaders || !reused || r == wctimeout) return r;
  webpark(conn);
 }
}
