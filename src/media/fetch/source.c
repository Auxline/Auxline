// SPDX-License-Identifier: Apache-2.0
#include "source.h"
#include "crypto.h"
#include "bytes.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
mstatus weberror(mstatus stop, webrc rc) { return stop != mediaok ? stop : rc == wctimeout ? timedout : nonetwork; }
webrc webget(webconn **conn, weburl *url, const char *fields, const webcheck *check) {
 for(unsigned hops = 0; hops < 6; ++hops) {
  const int64_t now = monoms();
  const webrc rc = webask(conn, &(webreq){.url = url, .method = "GET", .fields = fields}, check, now + 3000, now + 8000);
  if(rc != wcheaders || (*conn)->head.status / 100 != 3 || !urlhop(url, httpfind(&(*conn)->head, "Location"))) return rc;
 }
 return wcheaders;
}
static bool stopped(const void *input) { return iocheck(input) != mediaok; }
static mstatus refused(unsigned status) { return status / 100 != 5 && status != 408 && status != 429 ? noaccess : nonetwork; }
typedef struct websource {
 mediain input;
 webconn *conn;
 weburl *url;
 uint64_t total, first, left;
 strview body;
 httpreply *opening;
} websource;
static const uint8_t *srckeep(void *self, size_t *left) {
 websource *s = self;
 const uint64_t at = s->input.position - s->first;
 if(at < s->body.size) {
  *left = s->body.size - at;
  return (const uint8_t *)s->body.data + at;
 }
 if(s->opening && s->input.position < s->opening->size) {
  *left = s->opening->size - s->input.position;
  return s->opening->data + s->input.position;
 }
 return nullptr;
}
static mstatus pump(websource *s, const webcheck *check) {
 s->first += s->body.size;
 s->body = (strview){};
 const webrc rc = webstep(s->conn, check, monoms() + 8000, &s->body);
 if(rc != wcbody) return weberror(iocheck(&s->input), rc);
 s->left -= s->body.size;
 if(s->opening) replyadd(s->opening, s->body);
 const uint64_t next = s->first + s->body.size + s->left;
 if(s->left < 65536 && !s->conn->ahead && next < s->total) {
  char text[9216];
  size_t n = (size_t)snprintf(text, sizeof(text), "GET %s HTTP/1.1\r\nHost: %s\r\nRange: bytes=%" PRIu64 "-%" PRIu64 "\r\n" webfields "\r\n", s->url->target, s->url->host, next,
                              next + 262143);
  sockwrite(s->conn->stream, text, n, &n);
  s->conn->ahead = true;
 }
 return mediaok;
}
static mstatus load(websource *s) {
 const webcheck check = {stopped, &s->input};
 const uint64_t first = s->input.position, limit = s->total ? 262144 : 65536;
 if(first - s->first < s->body.size + s->left) return pump(s, &check);
 const bool asked = s->conn && s->conn->ahead && first == s->first + s->body.size && (httpnext(s->conn), webstep(s->conn, &check, monoms() + 8000, &s->body) == wcheaders);
 char fields[512];
 snprintf(fields, sizeof(fields), "Range: bytes=%" PRIu64 "-%" PRIu64 "\r\n" webfields, first, first + limit - 1);
 s->body = (strview){};
 s->left = 0;
 weburl url;
 urlcopy(&url, s->url);
 const webrc rc = asked ? wcheaders : webget(&s->conn, &url, fields, &check);
 s->url = urlkeep(s->url, &url);
 if(rc != wcheaders) return weberror(iocheck(&s->input), rc);
 const webhead *head = &s->conn->head;
 setsockopt(s->conn->stream->fd, SOL_SOCKET, SO_RCVBUF, &(int){65536}, sizeof(int));
 strview range = httpfind(head, "Content-Range");
 textsplit(&range, '/');
 uint64_t total = head->length;
 if(head->status >= 300) return refused(head->status);
 asciiuint(range.data, range.size, 10, UINT64_MAX, &total);
 if(!total) return nosource;
 replyfree(s->opening);
 s->opening = s->total ? nullptr : calloc(1, sizeof(*s->opening));
 s->total = total;
 s->first = first;
 s->left = head->length;
 if(s->opening) replyroom(s->opening, s->left);
 return mediaok;
}
static mstatus srcread(void *self, uint8_t *buffer, size_t cap, size_t *read) {
 websource *s = self;
 for(;;) {
  if(s->total && s->input.position >= s->total) return mediaeof;
  size_t left;
  const uint8_t *data = srckeep(s, &left);
  if(data) {
   *read = cap < left ? cap : left;
   memcpy(buffer, data, *read);
   s->input.position += *read;
   return mediaok;
  }
  const mstatus status = load(s);
  if(status != mediaok) return status;
 }
}
static mstatus srcsize(void *self, uint64_t *size) {
 websource *s = self;
 const mstatus status = s->total ? mediaok : load(s);
 *size = s->total;
 return status;
}
static mstatus srcseek(void *self, uint64_t position) {
 websource *s = self;
 uint64_t size;
 const mstatus status = srcsize(s, &size);
 if(status == mediaok) s->input.position = position;
 return status;
}
static void srcfree(void *self) {
 websource *s = self;
 webpark(&s->conn);
 replyfree(s->opening);
 free(s->url);
 free(s);
}
mstatus openhttp(strview url, mediain **out) {
 static const inops ops = {.read = srcread, .borrow = srckeep, .seek = srcseek, .size = srcsize, .destroy = srcfree};
 websource *s = calloc(1, sizeof(*s));
 s->input.ops = &ops;
 *out = &s->input;
 s->url = urlnew(url);
 return s->url ? mediaok : nosource;
}
typedef struct stripe {
 mediain input;
 mediain *inner;
 bfkey key;
 uint64_t chunk;
 size_t have;
 uint8_t data[6144];
} stripe;
static mstatus strfill(stripe *s) {
 const uint64_t at = s->input.position / 6144;
 if(s->have && at == s->chunk) return mediaok;
 mstatus status = (s->inner->cancel = s->input.cancel, s->have = 0, s->inner->ops->seek(s->inner, at * 6144));
 for(size_t read; status == mediaok && s->have < sizeof(s->data); s->have += status == mediaok ? read : 0)
  status = s->inner->ops->read(s->inner, s->data + s->have, sizeof(s->data) - s->have, &read);
 if(status != mediaok && !(status == mediaeof && s->have)) return status;
 if((s->chunk = at, s->have >= 2048)) bfopen(&s->key, s->data);
 return mediaok;
}
static mstatus strread(void *self, uint8_t *buffer, size_t cap, size_t *read) {
 stripe *s = self;
 *read = 0;
 while(*read < cap) {
  const mstatus status = strfill(s);
  if(status != mediaok) return *read ? mediaok : status;
  const size_t at = (size_t)(s->input.position % 6144), left = s->have > at ? s->have - at : 0, n = cap - *read < left ? cap - *read : left;
  if(!left) return *read ? mediaok : mediaeof;
  memcpy(buffer + *read, s->data + at, n), s->input.position += n, *read += n;
 }
 return mediaok;
}
static mstatus strseek(void *self, uint64_t position) { return ((stripe *)self)->input.position = position, mediaok; }
static mstatus strsize(void *self, uint64_t *size) {
 stripe *s = self;
 return s->inner->cancel = s->input.cancel, s->inner->ops->size(s->inner, size);
}
static void strfree(void *self) { inputfree(((stripe *)self)->inner), free(self); }
mstatus wrapstr(mediain **io, strview id, const char *master) {
 static const inops ops = {.read = strread, .seek = strseek, .size = strsize, .destroy = strfree};
 stripe *s = calloc(1, sizeof(*s));
 uint8_t digest[16], key[16];
 md5(digest, id.data, id.size);
 for(size_t i = 0; i < 16; ++i)
  key[i] = (uint8_t)("0123456789abcdef"[digest[i / 2] >> (i % 2 ? 0 : 4) & 15] ^ "0123456789abcdef"[digest[8 + i / 2] >> (i % 2 ? 0 : 4) & 15] ^ master[i]);
 return bfinit(&s->key, key), s->input.ops = &ops, s->input.cancel = (*io)->cancel, s->inner = *io, *io = &s->input, mediaok;
}
