// SPDX-License-Identifier: Apache-2.0
#include "service/service.h"
typedef struct lrcline {
 i64 time;
 const char *text;
 uz at, size;
} lrcline;
typedef struct lyrics {
 json body;
 lrcline *lines;
 uz count;
} lyrics;
typedef struct lrcjob {
 job job;
 Service *service;
 wsreply *reply;
 u64 id;
 i64 lenms;
 unsigned status;
 lyrics data;
 char url[2048], song[2048];
} lrcjob;
typedef struct livelrc {
 u64 rev, id;
 lyrics data;
 uz line;
 bool told;
} livelrc;
static void clear(lyrics *l) {
 free(l->body.data);
 free(l->lines);
 *l= (lyrics){};
}
void lrcfree(livelrc *live) {
 if(live) clear(&live->data);
 free(live);
}
static bool stamp(const char **at, i64 *time) {
 char *end;
 if(**at != '[' || !asciinum((unsigned char)at[0][1])) return false;
 long minutes= 0;
 for(end= (char *)(uptr)*at + 1; *end >= '0' && *end <= '9'; ++end) minutes= minutes * 10 + *end - '0';
 if(*end != ':') return false;
 const double seconds= strtod(end + 1, &end);
 if(*end != ']') return false;
 *time= minutes * 60000 + (i64)(seconds * 1000 + 0.5);
 *at= end + 1;
 return true;
}
static int earlier(const void *a, const void *b) {
 const lrcline *l= a, *r= b;
 return l->time != r->time ? (l->time > r->time) - (l->time < r->time) : (l->text > r->text) - (l->text < r->text);
}
static void split(lyrics *out, const char *text, i64 lenms) {
 uz cap= 0;
 while(*text) {
  const uz first= out->count;
  for(i64 time; stamp(&text, &time);) {
   if(out->count == cap) out->lines= growarray(out->lines, &cap, cap + 1, 32, sizeof(*out->lines));
   out->lines[out->count++]= (lrcline){.time= time};
  }
  text+= strspn(text, " ");
  const uz size= strcspn(text, "\r\n");
  for(uz i= first; i < out->count; ++i) {
   out->lines[i].text= text;
   out->lines[i].size= size;
  }
  text+= size;
  text+= strspn(text, "\r\n");
 }
 qsort(out->lines, out->count, sizeof(*out->lines), earlier);
 while(out->count && out->lines[out->count - 1].time > lenms) --out->count;
}
static unsigned format(lyrics *out, jval *root, i64 lenms) {
 jval *plain= jget(root, "plainLyrics");
 const char *synced= jstrv(jget(root, "syncedLyrics"));
 if(synced) split(out, synced, lenms);
 if(jistrue(jget(root, "instrumental")) || (!out->count && !jlen(plain))) return 204;
 json *b= &out->body;
 add(b, "{\"sourceName\":\"lrclib\",\"provider\":\"lrclib\",\"text\":");
 if(jisstr(plain)) quote(b, jsontext(plain));
 else add(b, "null");
 add(b, ",\"lines\":[");
 for(uz i= 0; i < out->count; ++i) {
  lrcline *l= &out->lines[i];
  if(i) add(b, ",");
  l->at= b->size;
  add(b, "{\"timestamp\":%ld,\"duration\":%ld,\"line\":", l->time, (i + 1 < out->count ? l[1].time : lenms) - l->time);
  quote(b, (strview){l->text, l->size});
  add(b, ",\"plugin\":{}}");
  l->size= b->size - l->at;
 }
 add(b, "],\"plugin\":{}}");
 return 200;
}
static void work(job *j) {
 lrcjob *l= (lrcjob *)j;
 const strview app= textfrom("Lrclib-App-Id: pkXsiZ-nVM17wsgIsb2it7LSNKO4fW9Tgal983Yusfg");
 const i64 begun= monoms();
 httpreply *body;
 long code;
 const char *why;
 grab(&(fetchreq){.url= textfrom(l->url), .agent= textfrom(useragent), .waitms= 4000, .headers= &app, .nheads= 1}, &body, &code, &why);
 l->status= code == 404 ? 204 : 502;
 if(code == 200) {
  jdoc *doc= jsonbody(body);
  l->status= format(&l->data, jroot(doc), l->lenms);
  jfree(doc);
 }
 replyfree(body);
 if(l->status > 500) logline(logwarn, "lyrics", "lrclib · %s · failed · %s", l->song, logms(monoms() - begun).text);
}
static void answer(wsreply *reply, unsigned status, const json *body) {
 replysend(reply, status, "application/json",
           status == 200 ? jsonview(body) : textfrom(status == 400 ? "{\"error\":\"invalid encoded track\"}" : "{\"error\":\"lyrics provider unavailable\"}"));
}
static void done(job *j) {
 lrcjob *l= (lrcjob *)j;
 Service *s= l->service;
 if(l->reply) answer(l->reply, l->status, &l->data.body);
 for(player *p= s->players; p; p= p->next) {
  if(!p->lyrics || p->lyrics->id != l->id) continue;
  p->lyrics->id= u64max;
  p->lyrics->data= l->data;
  l->data= (lyrics){};
 }
 clear(&l->data);
 free(l);
}
static unsigned start(Service *s, const trackref *t, wsreply *reply, u64 *id) {
 if(!t->title.size || !t->author.size || t->lenms < 1000 || t->lenms > 3'600'000) return 204;
 lrcjob *l= malloc(sizeof(*l));
 *l= (lrcjob){.job= {.work= work, .done= done}, .service= s, .reply= reply, .id= *id= ++s->lrcids, .lenms= t->lenms, .status= 503};
 uz n= (uz)snprintf(l->url, sizeof(l->url), "https://lrclib.net/api/get?duration=%ld&track_name=", (t->lenms + 500) / 1000);
 const bool ok= urlencode(l->url, sizeof(l->url) - 16, &n, t->title);
 memcpy(l->url + n, "&artist_name=", 14);
 n+= 13;
 if(!ok || !urlencode(l->url, sizeof(l->url), &n, t->author)) {
  free(l);
  return 204;
 }
 snprintf(l->song, sizeof(l->song), "%.*s · %.*s", (int)t->author.size, t->author.data, (int)t->title.size, t->title.data);
 jobadd(s, &l->job);
 return 200;
}
void lrcload(Service *s, const wsreq *req, wsreply *reply) {
 char text[16384];
 strview encoded;
 u64 id;
 trackref *track= querytext(req->query, "track", text, sizeof(text), &encoded) ? trackdec(encoded) : nullptr;
 const unsigned status= track ? start(s, track, reply, &id) : 400;
 if(status != 200) answer(reply, status, nullptr);
 free(track);
}
void lrcsub(Service *s, player *p, bool on) {
 if(!on) {
  lrcfree(p->lyrics);
  p->lyrics= nullptr;
  decklyric(p->deck, i64max);
 } else if(!p->lyrics) {
  p->lyrics= calloc(1, sizeof(*p->lyrics));
  svcwake(s);
 }
}
static uz lineat(const lyrics *l, i64 position) {
 uz n= 0;
 while(n < l->count && l->lines[n].time <= position) ++n;
 return n - 1;
}
static void tell(Service *s, const player *p, uz line, bool skipped) {
 const lyrics *l= &p->lyrics->data;
 json b= {};
 add(&b, "{\"op\":\"event\",\"type\":\"Lyrics%sEvent\",\"guildId\":\"%s\"", line != uzmax ? "Line" : l->count ? "Found" : "NotFound", p->now->guild);
 if(line != uzmax) {
  add(&b, ",\"lineIndex\":%zu,\"skipped\":%s,\"line\":", line, yes(skipped));
  raw(&b, (strview){l->body.data + l->lines[line].at, l->lines[line].size});
 } else if(l->count) {
  add(&b, ",\"lyrics\":");
  raw(&b, jsonview(&l->body));
 }
 add(&b, "}");
 deliver(s, p->owner, &b);
}
void lrctick(Service *s) {
 for(player *p= s->players; p; p= p->next) {
  livelrc *l= p->lyrics;
  if(!l) continue;
  const plr *now= p->now;
  const u64 rev= now->track ? now->srcrev : 0;
  if(l->rev != rev || !p->owner->connid) decklyric(p->deck, i64max);
  if(l->rev != rev) {
   clear(&l->data);
   *l= (livelrc){.rev= rev, .line= uzmax};
  }
  if(rev && !l->id && start(s, &now->track->view, nullptr, &l->id) != 200) l->id= u64max;
  if(l->id != u64max) continue;
  if(!p->owner->connid) {
   l->told= false;
   l->line= uzmax;
   continue;
  }
  if(!l->told) tell(s, p, uzmax, false);
  l->told= true;
  i64 at= now->posms;
  if(!l->data.count || (p->deck && !deckpos(p->deck, now->trackgen, &at))) continue;
  const uz line= lineat(&l->data, at), next= line + 1;
  if(line != l->line && line != uzmax) tell(s, p, line, line != l->line + 1);
  l->line= line;
  decklyric(p->deck, next < l->data.count ? l->data.lines[next].time : i64max);
 }
}
