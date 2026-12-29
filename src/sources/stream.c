// SPDX-License-Identifier: Apache-2.0
#include "crypto.h"
#include "sources/sources.h"
#define webfields "User-Agent: " useragent "\r\nAccept: */*\r\nAccept-Encoding: identity\r\n"
static mstatus weberror(mstatus stop, webrc rc) { return stop != mediaok ? stop : rc == wctimeout ? timedout : nonetwork; }
static webrc webget(webconn **conn, weburl *url, const char *fields, const webcheck *check) {
 for(unsigned hops= 0; hops < 6; ++hops) {
  const i64 now= monoms();
  const webrc rc= webask(conn, &(webreq){.url= url, .method= "GET", .fields= fields}, check, now + 3000, now + 8000);
  if(rc != wcheaders || (*conn)->head.status / 100 != 3 || !urlhop(url, httpfind(&(*conn)->head, "Location"))) return rc;
 }
 return wcheaders;
}
static bool stopped(const void *input) { return iocheck(input) != mediaok; }
static mstatus denied(unsigned status) { return status / 100 != 5 && status != 408 && status != 429 ? noaccess : nonetwork; }
typedef struct websource {
 mediain input;
 webconn *conn;
 weburl *url;
 u64 total, first, left;
 strview body;
 httpreply *opening;
} websource;
static const u8 *srckeep(void *self, uz *left) {
 websource *s= self;
 const u64 at= s->input.position - s->first;
 if(at < s->body.size) {
  *left= s->body.size - at;
  return (const u8 *)s->body.data + at;
 }
 if(s->opening && s->input.position < s->opening->size) {
  *left= s->opening->size - s->input.position;
  return s->opening->data + s->input.position;
 }
 return nullptr;
}
static bool pump(websource *s, const webcheck *check) {
 s->first+= s->body.size;
 s->body= (strview){};
 if(webstep(s->conn, check, monoms() + 8000, &s->body) != wcbody) return false;
 s->left-= s->body.size;
 if(s->opening) replyadd(s->opening, s->body);
 const u64 next= s->first + s->body.size + s->left;
 if(s->left < 65536 && !s->conn->ahead && next < s->total) {
  char text[9216];
  uz n= (uz)snprintf(text, sizeof(text), "GET %s HTTP/1.1\r\nHost: %s\r\nRange: bytes=%lu-%lu\r\n" webfields "\r\n", s->url->target, s->url->host, next, next + 262143);
  sockwrite(s->conn->stream, text, n, &n);
  s->conn->ahead= true;
 }
 return true;
}
static mstatus load(websource *s) {
 const webcheck check= {stopped, &s->input};
 const u64 first= s->input.position, limit= s->total ? 262144 : 65536;
 if(first - s->first < s->body.size + s->left && pump(s, &check)) return mediaok;
 const bool asked= s->conn && s->conn->ahead && first == s->first + s->body.size && (httpnext(s->conn), webstep(s->conn, &check, monoms() + 8000, &s->body) == wcheaders);
 char fields[512];
 snprintf(fields, sizeof(fields), "Range: bytes=%lu-%lu\r\n" webfields, first, first + limit - 1);
 s->body= (strview){};
 s->left= 0;
 weburl url;
 urlcopy(&url, s->url);
 const webrc rc= asked ? wcheaders : webget(&s->conn, &url, fields, &check);
 s->url= urlkeep(s->url, &url);
 if(rc != wcheaders) return weberror(iocheck(&s->input), rc);
 const webhead *head= &s->conn->head;
 setsockopt(s->conn->stream->fd, solsock, rcvbuf, &(int){65536}, sizeof(int));
 strview range= httpfind(head, "Content-Range");
 textsplit(&range, '/');
 u64 total= head->length;
 if(head->status >= 300) return denied(head->status);
 asciiuint(range.data, range.size, 10, u64max, &total);
 if(!total) return nosource;
 replyfree(s->opening);
 s->opening= s->total ? nullptr : calloc(1, sizeof(*s->opening));
 s->total= total;
 s->first= first;
 s->left= head->length;
 if(s->opening) replyroom(s->opening, s->left);
 return mediaok;
}
static mstatus srcread(void *self, u8 *buffer, uz cap, uz *read) {
 websource *s= self;
 for(;;) {
  if(s->total && s->input.position >= s->total) return mediaeof;
  uz left;
  const u8 *data= srckeep(s, &left);
  if(data) {
   *read= cap < left ? cap : left;
   memcpy(buffer, data, *read);
   s->input.position+= *read;
   return mediaok;
  }
  const mstatus status= load(s);
  if(status != mediaok) return status;
 }
}
static mstatus srcsize(void *self, u64 *size) {
 websource *s= self;
 const mstatus status= s->total ? mediaok : load(s);
 *size= s->total;
 return status;
}
static mstatus srcseek(void *self, u64 position) {
 websource *s= self;
 u64 size;
 const mstatus status= srcsize(s, &size);
 if(status == mediaok) s->input.position= position;
 return status;
}
static void srcfree(void *self) {
 websource *s= self;
 webpark(&s->conn);
 replyfree(s->opening);
 free(s->url);
 free(s);
}
mediain *openhttp(weburl *url) {
 static const inops ops= {.read= srcread, .borrow= srckeep, .seek= srcseek, .size= srcsize, .destroy= srcfree};
 websource *s= calloc(1, sizeof(*s));
 s->input.ops= &ops;
 s->url= url;
 return &s->input;
}
typedef struct stripe {
 mediain input;
 mediain *inner;
 bfkey key;
 u64 chunk;
 uz have;
 u8 data[6144];
} stripe;
static mstatus stripfill(stripe *s) {
 const u64 at= s->input.position / 6144;
 if(s->have && at == s->chunk) return mediaok;
 mstatus status= (s->have= 0, s->inner->ops->seek(s->inner, at * 6144));
 for(uz read; status == mediaok && s->have < sizeof(s->data); s->have+= status == mediaok ? read : 0)
  status= s->inner->ops->read(s->inner, s->data + s->have, sizeof(s->data) - s->have, &read);
 if(status != mediaok && !(status == mediaeof && s->have)) return status;
 if((s->chunk= at, s->have >= 2048)) bfopen(&s->key, s->data);
 return mediaok;
}
static mstatus stripread(void *self, u8 *buffer, uz cap, uz *read) {
 stripe *s= self;
 *read= 0;
 while(*read < cap) {
  const mstatus status= stripfill(s);
  if(status != mediaok) return *read ? mediaok : status;
  const uz at= (uz)(s->input.position % 6144), left= s->have > at ? s->have - at : 0, n= cap - *read < left ? cap - *read : left;
  if(!left) return *read ? mediaok : mediaeof;
  memcpy(buffer + *read, s->data + at, n), s->input.position+= n, *read+= n;
 }
 return mediaok;
}
static mstatus stripseek(void *self, u64 position) { return ((stripe *)self)->input.position= position, mediaok; }
static mstatus stripsize(void *self, u64 *size) {
 mediain *inner= ((stripe *)self)->inner;
 return inner->ops->size(inner, size);
}
static void stripfree(void *self) { inputfree(((stripe *)self)->inner), free(self); }
mediain *wrapstrip(mediain *inner, strview id, const char *master) {
 static const inops ops= {.read= stripread, .seek= stripseek, .size= stripsize, .destroy= stripfree};
 stripe *s= calloc(1, sizeof(*s));
 u8 digest[16], key[16];
 md5(digest, id.data, id.size);
 for(uz i= 0; i < 16; ++i) key[i]= (u8)("0123456789abcdef"[digest[i / 2] >> (i % 2 ? 0 : 4) & 15] ^ "0123456789abcdef"[digest[8 + i / 2] >> (i % 2 ? 0 : 4) & 15] ^ master[i]);
 return bfinit(&s->key, key), s->input.ops= &ops, s->input.cancel= inner->cancel, s->inner= inner, &s->input;
}
enum { landed, ahead, awaited, dropped };
typedef struct hlssource {
 mediain input;
 weburl *base;
 webconn *conn;
 httpreply *manifest, *body, *next;
 strview init, *segments;
 u64 *ends, live;
 uz count, index;
 thrd thread;
 _Atomic unsigned char state;
 mstatus status;
} hlssource;
static mstatus stopwhy(const hlssource *s) {
 const unsigned char state= aload(&s->state, acq);
 return state == dropped ? cancelled : state == ahead ? mediaok : iocheck(&s->input);
}
static bool halted(const void *s) { return stopwhy(s) != mediaok; }
static mstatus fetch(hlssource *s, weburl *url, httpreply **out) {
 const webcheck check= {halted, s};
 webrc rc= webget(&s->conn, url, webfields, &check);
 const strview at= rc == wcheaders ? httpfind(&s->conn->head, "X-Sequence-Num") : (strview){};
 asciiuint(at.data, at.size, 10, u64max, &s->live);
 if(rc == wcheaders && s->conn->head.status == 200) rc= webbody(s->conn, &check, out);
 return rc == wcdone ? mediaok : weberror(stopwhy(s), rc);
}
static mstatus getseg(hlssource *s, uz index, httpreply **out) {
 weburl url;
 urlcopy(&url, s->base);
 if(s->segments) urlhop(&url, index == uzmax ? s->init : s->segments[index]);
 else snprintf(url.target + strlen(url.target), 32, "&%s=%lu", s->live ? "sq" : "headm", s->live ? s->live + 1 : 2);
 return fetch(s, &url, out);
}
static mstatus readmpd(hlssource *s) {
 weburl url;
 urlcopy(&url, s->base);
 mstatus status= fetch(s, &url, &s->manifest);
 if(status != mediaok) return status;
 s->base= urlkeep(s->base, &url);
 replyadd(s->manifest, (strview){"\n", 2});
 strview rest= {(const char *)s->manifest->data, s->manifest->size - 1};
 uz lines= 0;
 for(uz i= 0; i < rest.size; ++i) lines+= rest.data[i] == '\n';
 s->segments= malloc(lines * sizeof(*s->segments));
 s->ends= malloc(lines * sizeof(*s->ends));
 u64 end= 0;
 while(rest.size) {
  strview line= textsplit(&rest, '\n');
  if(texttake(&line, "#EXT-X-MAP:URI=\"")) s->init= textsplit(&line, '"');
  else if(texttake(&line, "#EXTINF:")) end+= (u64)llrint(strtod(line.data, nullptr) * 1e6);
  else if(line.size && *line.data != '#') {
   s->segments[s->count]= line;
   s->ends[s->count++]= end;
  }
 }
 return s->count ? mediaok : nosource;
}
static mstatus hlssegs(void *self, const u64 **ends, uz *count) {
 hlssource *s= self;
 const mstatus status= s->count ? mediaok : readmpd(s);
 *ends= s->ends;
 *count= s->count;
 return status;
}
static int worker(void *self) {
 hlssource *s= self;
 s->status= getseg(s, s->index, &s->next);
 astore(&s->state, landed, rel);
 return 0;
}
static void join(hlssource *s, unsigned char state) {
 if(s->index == uzmax) return;
 astore(&s->state, state, rel);
 waiting(true);
 thjoin(s->thread, nullptr);
 waiting(false);
 astore(&s->state, landed, relaxed);
 s->index= uzmax;
}
static void drop(hlssource *s) {
 join(s, dropped);
 replyfree(s->next);
 s->next= nullptr;
}
static void hlsahead(void *self, uz index) {
 hlssource *s= self;
 if(s->index == index) return;
 drop(s);
 s->index= index;
 astore(&s->state, ahead, relaxed);
 thnew(&s->thread, worker, s);
}
static mstatus hlsseg(void *self, uz index, const u8 **data, uz *size) {
 hlssource *s= self;
 replyfree(s->body);
 s->body= nullptr;
 if(index != uzmax && s->index == index) {
  join(s, awaited);
  s->body= s->next;
  s->next= nullptr;
 } else {
  drop(s);
  s->status= getseg(s, index, &s->body);
 }
 if(s->body) {
  *data= s->body->data;
  *size= s->body->size;
 }
 return s->status;
}
static void hlsfree(void *self) {
 hlssource *s= self;
 drop(s);
 webpark(&s->conn);
 replyfree(s->manifest);
 replyfree(s->body);
 free(s->segments);
 free(s->ends);
 free(s->base);
 free(s);
}
mediain *hlsstart(weburl *url) {
 static const inops ops= {.destroy= hlsfree, .segments= hlssegs, .segment= hlsseg, .prefetch= hlsahead};
 hlssource *s= calloc(1, sizeof(*s));
 s->index= uzmax;
 if(strstr(url->target, "&live=1")) s->ends= calloc(s->count= 2, sizeof(*s->ends));
 s->input.ops= &ops;
 s->base= url;
 return &s->input;
}
