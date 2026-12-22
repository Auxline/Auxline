// SPDX-License-Identifier: Apache-2.0
#include "source.h"
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <threads.h>
enum { landed, ahead, awaited, dropped };
typedef struct hlssource {
 mediain input;
 weburl *base;
 webconn *conn;
 httpreply *manifest, *body, *next;
 strview init, *segments;
 uint64_t *ends;
 size_t count, index;
 thrd_t thread;
 atomic_uchar state;
 mediastatus status;
} hlssource;
static mediastatus stopwhy(const hlssource *s) {
 const unsigned char state = atomic_load_explicit(&s->state, memory_order_acquire);
 return state == dropped ? cancelled : state == ahead ? mediaok : iocheck(&s->input);
}
static bool halted(const void *s) { return stopwhy(s) != mediaok; }
static mediastatus fetch(hlssource *s, weburl *url, httpreply **out) {
 const webcheck check = {halted, s};
 webrc rc = webget(&s->conn, url, webfields, &check, 8000);
 if(rc == wcheaders && s->conn->head.status == 200) rc = webbody(s->conn, &check, out);
 return rc == wcdone ? mediaok : weberror(stopwhy(s), rc);
}
static mediastatus getsegment(hlssource *s, size_t index, httpreply **out) {
 weburl url;
 urlcopy(&url, s->base);
 return urlredirect(&url, index == SIZE_MAX ? s->init : s->segments[index]) ? fetch(s, &url, out) : nosource;
}
static mediastatus readmpd(hlssource *s) {
 weburl url;
 urlcopy(&url, s->base);
 mediastatus status = fetch(s, &url, &s->manifest);
 if(status != mediaok) return status;
 weburl *kept = urlkeep(s->base, &url);
 if(!kept) return nomemory;
 s->base = kept;
 if(!replyadd(s->manifest, (strview){"\n", 2})) return nomemory;
 strview rest = {(const char *)s->manifest->data, s->manifest->size - 1};
 size_t lines = 0;
 for(size_t i = 0; i < rest.size; ++i) lines += rest.data[i] == '\n';
 s->segments = malloc(lines * sizeof(*s->segments));
 s->ends = malloc(lines * sizeof(*s->ends));
 if(!s->segments || !s->ends) return nomemory;
 uint64_t end = 0;
 while(rest.size) {
  strview line = textsplit(&rest, '\n');
  if(line.size && line.data[line.size - 1] == '\r') --line.size;
  if(texttake(&line, "#EXT-X-MAP:URI=\"")) s->init = textsplit(&line, '"');
  else if(texttake(&line, "#EXTINF:")) end += (uint64_t)llrint(strtod(line.data, nullptr) * 1e6);
  else if(line.size && *line.data != '#') {
   s->segments[s->count] = line;
   s->ends[s->count++] = end;
  }
 }
 return s->count ? mediaok : nosource;
}
static mediastatus hlssegments(void *self, const uint64_t **ends, size_t *count) {
 hlssource *s = self;
 const mediastatus status = s->manifest ? mediaok : readmpd(s);
 *ends = s->ends;
 *count = s->count;
 return status;
}
static int worker(void *self) {
 hlssource *s = self;
 s->status = getsegment(s, s->index, &s->next);
 atomic_store_explicit(&s->state, landed, memory_order_release);
 return 0;
}
static void join(hlssource *s, unsigned char state) {
 if(s->index == SIZE_MAX) return;
 atomic_store_explicit(&s->state, state, memory_order_release);
 thrd_join(s->thread, nullptr);
 atomic_store_explicit(&s->state, landed, memory_order_relaxed);
 s->index = SIZE_MAX;
}
static void drop(hlssource *s) {
 join(s, dropped);
 replyfree(s->next);
 s->next = nullptr;
}
static void hlsprefetch(void *self, size_t index) {
 hlssource *s = self;
 if(s->index == index) return;
 drop(s);
 s->index = index;
 atomic_store_explicit(&s->state, ahead, memory_order_relaxed);
 if(thrd_create(&s->thread, worker, s) == thrd_success) return;
 atomic_store_explicit(&s->state, landed, memory_order_relaxed);
 s->index = SIZE_MAX;
}
static mediastatus hlssegment(void *self, size_t index, const uint8_t **data, size_t *size) {
 hlssource *s = self;
 replyfree(s->body);
 s->body = nullptr;
 if(index != SIZE_MAX && s->index == index) {
  join(s, awaited);
  s->body = s->next;
  s->next = nullptr;
 } else {
  drop(s);
  s->status = getsegment(s, index, &s->body);
 }
 if(s->body) {
  *data = s->body->data;
  *size = s->body->size;
 }
 return s->status;
}
static void hlsfree(void *self) {
 hlssource *s = self;
 drop(s);
 webpark(&s->conn);
 replyfree(s->manifest);
 replyfree(s->body);
 free(s->segments);
 free(s->ends);
 free(s->base);
 free(s);
}
mediastatus hlsstart(strview url, mediain **out) {
 static const inops ops = {.destroy = hlsfree, .segments = hlssegments, .segment = hlssegment, .prefetch = hlsprefetch};
 hlssource *s = calloc(1, sizeof(*s));
 if(!s) return nomemory;
 s->index = SIZE_MAX;
 s->input.ops = &ops;
 *out = &s->input;
 s->base = urlnew(url);
 return s->base ? mediaok : nosource;
}
