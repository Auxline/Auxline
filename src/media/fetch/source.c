// SPDX-License-Identifier: Apache-2.0
#include "source.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
mediastatus weberror(mediastatus stop, webrc rc) { return stop != mediaok ? stop : rc == wctimeout ? timedout : rc == wcnomem ? nomemory : nonetwork; }
webrc webget(webconn **conn, weburl *url, const char *fields, const webcheck *check, int64_t wait) {
 for(unsigned hops = 0; hops < 6; ++hops) {
  const int64_t now = mono_ms();
  const webrc rc = webask(conn, &(webreq){.url = url, .method = "GET", .fields = fields}, check, now + 3000, now + wait);
  if(rc != wcheaders || (*conn)->head.status / 100 != 3 || !urlredirect(url, httpfind(&(*conn)->head, "Location"))) return rc;
 }
 return wcheaders;
}
static bool stopped(const void *input) { return iocheck(input) != mediaok; }
static mediastatus refused(unsigned status) { return status / 100 != 5 && status != 408 && status != 429 ? noaccess : nonetwork; }
typedef struct websource {
 mediain input;
 webconn *conn;
 weburl *url;
 uint64_t total, first, left;
 strview body;
 httpreply *opening;
} websource;
static const uint8_t *sourcekeep(void *self, size_t *left) {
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
static mediastatus pump(websource *s, const webcheck *check) {
 s->first += s->body.size;
 s->body = (strview){};
 const webrc rc = webstep(s->conn, check, mono_ms() + 8000, &s->body);
 if(rc != wcbody) return weberror(iocheck(&s->input), rc);
 s->left -= s->body.size;
 return !s->opening || replyadd(s->opening, s->body) ? mediaok : nomemory;
}
static mediastatus load(websource *s) {
 const webcheck check = {stopped, &s->input};
 const uint64_t first = s->input.position, limit = s->total ? 262144 : 65536;
 if(first - s->first < s->body.size + s->left) return pump(s, &check);
 char fields[512];
 snprintf(fields, sizeof(fields), "Range: bytes=%" PRIu64 "-%" PRIu64 "\r\n%s" webfields, first, first + limit - 1, s->total ? "" : "Icy-MetaData: 1\r\n");
 s->body = (strview){};
 s->left = 0;
 weburl url;
 urlcopy(&url, s->url);
 const webrc rc = webget(&s->conn, &url, fields, &check, 8000);
 weburl *kept = urlkeep(s->url, &url);
 if(!kept) return nomemory;
 s->url = kept;
 if(rc != wcheaders) return weberror(iocheck(&s->input), rc);
 const webhead *head = &s->conn->head;
 const bool part = head->status == 206;
 strview range = httpfind(head, "Content-Range");
 textsplit(&range, '/');
 uint64_t total = head->length;
 if(head->status >= 300) return refused(head->status);
 if(part ? !asciiuint(range.data, range.size, 10, UINT64_MAX, &total) || !total : first || !total || total > 1 << 24) return nosource;
 if(head->icy && !s->total) return nosource;
 replyfree(s->opening);
 s->opening = s->total ? nullptr : calloc(1, sizeof(*s->opening));
 s->total = total;
 s->first = first;
 s->left = head->sized ? head->length : total - first < limit ? total - first : limit;
 return mediaok;
}
static mediastatus sourceread(void *self, uint8_t *buffer, size_t cap, size_t *read) {
 websource *s = self;
 for(;;) {
  if(s->total && s->input.position >= s->total) return mediaeof;
  size_t left;
  const uint8_t *data = sourcekeep(s, &left);
  if(data) {
   *read = cap < left ? cap : left;
   memcpy(buffer, data, *read);
   s->input.position += *read;
   return mediaok;
  }
  const mediastatus status = load(s);
  if(status != mediaok) return status;
 }
}
static mediastatus sourcesize(void *self, uint64_t *size) {
 websource *s = self;
 const mediastatus status = s->total ? mediaok : load(s);
 *size = s->total;
 return status;
}
static mediastatus sourceseek(void *self, uint64_t position) {
 websource *s = self;
 uint64_t size;
 const mediastatus status = sourcesize(s, &size);
 if(status == mediaok) s->input.position = position;
 return status;
}
static void sourcefree(void *self) {
 websource *s = self;
 webpark(&s->conn);
 replyfree(s->opening);
 free(s->url);
 free(s);
}
mediastatus openhttp(strview url, mediain **out) {
 static const inops ops = {.read = sourceread, .borrow = sourcekeep, .seek = sourceseek, .size = sourcesize, .destroy = sourcefree};
 websource *s = calloc(1, sizeof(*s));
 if(!s) return nomemory;
 s->input.ops = &ops;
 *out = &s->input;
 s->url = urlnew(url);
 return s->url ? mediaok : nosource;
}
typedef struct webradio {
 mediain input;
 webconn *conn;
 weburl url;
 strview body;
 uint64_t every, audio, skip;
 size_t kept;
 uint8_t replay[16 * 1024];
} webradio;
static mediastatus radioread(void *self, uint8_t *buffer, size_t cap, size_t *read) {
 webradio *r = self;
 size_t n;
 if(r->input.position < r->kept) {
  n = r->kept - r->input.position;
  if(n > cap) n = cap;
  memcpy(buffer, r->replay + r->input.position, n);
 } else {
  while(!r->body.size || (r->every && (r->skip || !r->audio))) {
   if(!r->body.size) {
    const webrc rc = webstep(r->conn, &(webcheck){stopped, &r->input}, mono_ms() + 30000, &r->body);
    if(rc == wcdone) return mediaeof;
    if(rc != wcbody) return weberror(iocheck(&r->input), rc);
    continue;
   }
   n = 1;
   if(r->skip) {
    n = r->skip < r->body.size ? r->skip : r->body.size;
    r->skip -= n;
   } else {
    r->skip = (uint8_t)*r->body.data * 16U;
    r->audio = r->every;
   }
   r->body = (strview){r->body.data + n, r->body.size - n};
  }
  n = cap < r->body.size ? cap : r->body.size;
  if(r->every && n > r->audio) n = r->audio;
  if(r->kept < sizeof(r->replay)) {
   if(n > sizeof(r->replay) - r->kept) n = sizeof(r->replay) - r->kept;
   memcpy(r->replay + r->kept, r->body.data, n);
   r->kept += n;
  }
  memcpy(buffer, r->body.data, n);
  if(r->every) r->audio -= n;
  r->body = (strview){r->body.data + n, r->body.size - n};
 }
 r->input.position += n;
 *read = n;
 return mediaok;
}
static mediastatus radioseek(void *self, uint64_t position) {
 webradio *r = self;
 if(position || r->input.position > r->kept) return nosource;
 r->input.position = 0;
 return mediaok;
}
static void radiofree(void *self) {
 webradio *r = self;
 httpfree(r->conn);
 free(r);
}
mediastatus openlive(strview url, stopflag *cancel, int64_t deadline_ns, mediain **out) {
 static const inops ops = {.read = radioread, .seek = radioseek, .destroy = radiofree};
 webradio *r = calloc(1, sizeof(*r));
 if(!r) return nomemory;
 r->input.ops = &ops;
 *out = &r->input;
 r->input.cancel = cancel;
 r->input.deadline_ns = deadline_ns;
 if(!urlparse(url, &r->url)) return nosource;
 const webrc rc = webget(&r->conn, &r->url, "Icy-MetaData: 1\r\n" webfields, &(webcheck){stopped, *out}, 30000);
 if(rc != wcheaders) return weberror(iocheck(*out), rc);
 if(r->conn->head.status != 200) return refused(r->conn->head.status);
 const strview every = httpfind(&r->conn->head, "icy-metaint");
 if(asciiuint(every.data, every.size, 10, SIZE_MAX, &r->every)) r->audio = r->every;
 return mediaok;
}
