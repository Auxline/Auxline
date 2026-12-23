// SPDX-License-Identifier: Apache-2.0
#include "fetch.h"
#include "ascii.h"
#include "media.h"
#include <stddefer.h>
#include <stdio.h>
bool urlencode(char *output, size_t cap, size_t *length, strview input) {
 for(size_t i = 0; i < input.size; ++i) {
  if(cap - *length < 4) return false;
  const unsigned char c = (unsigned char)input.data[i];
  *length += (size_t)sprintf(output + *length, asciialnum(c) || memchr("-_.~", c, 4) ? "%c" : "%%%02X", c);
 }
 return true;
}
static bool stopped(const void *context) {
 const fetchreq *q = context;
 return q->stop && q->stop(q->stoparg);
}
typedef struct progress {
 size_t at;
 int step;
} progress;
static bool enough(const fetchreq *q, strview text, progress seen[2]) {
 bool all = q->htmlcount;
 for(size_t i = 0; i < q->htmlcount; ++i)
  for(progress *p = &seen[i]; p->step < 2; ++p->step) {
   const char *mark = p->step ? q->htmlparts[i].close : q->htmlparts[i].open;
   const size_t size = strlen(mark);
   const char *hit = memmem(text.data + p->at, text.size - p->at, mark, size);
   if(!hit) {
    if(text.size - p->at >= size) p->at = text.size - size + 1;
    all = false;
    break;
   }
   p->at = (size_t)(hit - text.data) + size;
  }
 return all;
}
static webrc receive(const fetchreq *q, webconn *conn, const webcheck *check, int64_t until, httpreply *r) {
 if(q->want) {
  const strview value = httpfind(&conn->head, q->want);
  snprintf(q->got, q->gotmax, "%.*s", (int)value.size, value.data);
 }
 const bool packed = httphas(&conn->head, "Content-Encoding", "gzip");
 zip z = {};
 progress seen[2] = {};
 for(;;) {
  strview part;
  webrc rc = webstep(conn, check, until, &part);
  if(rc == wcbody) rc = packed ? unzip(&z, part, r) : replyadd(r, part) ? wcbody : wcnomem;
  if(rc != wcbody) return rc;
  if(conn->head.status == 200 && enough(q, replytext(r), seen)) return wcdone;
 }
}
mediastatus grab(const fetchreq *q, httpreply **body, long *httpstatus, const char **why) {
 *body = nullptr;
 *httpstatus = 0;
 weburl url;
 if(!urlparse(q->url, &url)) return blame(why, badmedia, "invalid provider url");
 url.net = q->net;
 bool accept = false;
 for(size_t i = 0; i < q->headercount; ++i) accept |= startsci(q->headers[i], "Accept:");
 const strview agent = q->agent.size ? q->agent : textfrom(useragent);
 char fields[512];
 snprintf(fields, sizeof(fields), "User-Agent: %.*s\r\nAccept-Encoding: gzip\r\n%s", (int)agent.size, agent.data, accept ? "" : "Accept: */*\r\n");
 const webreq ask = {.url = &url, .method = q->body.size ? "POST" : "GET", .fields = fields, .lines = q->headers, .count = q->headercount, .body = q->body};
 const webcheck check = {stopped, q};
 const int64_t now = mono_ms(), wait = q->timeout_ms ? q->timeout_ms : 10000;
 httpreply *reply = calloc(1, sizeof(*reply));
 if(!reply) return blame(why, nomemory, "out of memory");
 webconn *conn = nullptr;
 defer webpark(&conn);
 webrc rc = webask(&conn, &ask, &check, now + (wait < 5000 ? wait : 5000), now + wait);
 if(rc == wcheaders) rc = receive(q, conn, &check, now + wait, reply);
 if(rc == wcdone) {
  *httpstatus = conn->head.status;
  *body = reply;
  return mediaok;
 }
 replyfree(reply);
 if(stopped(q)) return blame(why, cancelled, "cancelled");
 if(rc == wctimeout) return blame(why, timedout, "source timed out");
 if(rc == wcnomem) return blame(why, nomemory, "out of memory");
 return blame(why, nonetwork, "source request failed");
}
