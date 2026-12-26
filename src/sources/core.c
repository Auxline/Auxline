// SPDX-License-Identifier: Apache-2.0
#include "service/service.h"
typedef struct block {
 struct block *next;
 uz cap, used;
 alignas(trackopt) char data[];
} block;
static void *room(results *r, uz size) {
 block *b= r->blocks;
 size= (size + alignof(trackopt) - 1) & ~(alignof(trackopt) - 1);
 if(!b || size > b->cap - b->used) {
  const uz cap= size > 4096 ? size : 4096;
  b= malloc(sizeof(*b) + cap);
  *b= (block){.next= r->blocks, .cap= cap};
  r->blocks= b;
 }
 b->used+= size;
 return b->data + b->used - size;
}
static void keep(results *r, strview *text) { *text= text->size ? textcopyz(room(r, text->size + 1), *text) : (strview){}; }
static results *resnew(loadkind type) {
 results *r= malloc(sizeof(*r) + 8 * sizeof(trackref) + sizeof(block) + 4096);
 block *b= (block *)((trackref *)(r + 1) + 8);
 *b= (block){.cap= 4096};
 *r= (results){.type= type, .selected= -1, .tracks= (trackref *)(r + 1), .cap= 8, .blocks= b};
 return r;
}
static void setlist(results *r, const listinfo *list) {
 listinfo *c= &r->list;
 *c= *list;
 strview *texts[]= {&c->name, &c->ident, &c->uri, &c->arturl, &c->author, &c->authorurl};
 for(uz i= 0; i < countof(texts); ++i) keep(r, texts[i]);
}
static void addtrack(results *r, const trackref *track) {
 if(r->count == r->cap) {
  if(r->cap == 8) r->tracks= memcpy(malloc(16 * sizeof(trackref)), r->tracks, 8 * sizeof(trackref)), r->cap= 16;
  else r->tracks= growarray(r->tracks, &r->cap, r->count + 1, 8, sizeof(*r->tracks));
 }
 trackref *t= &r->tracks[r->count++];
 *t= *track;
 strview *texts[]= {&t->title, &t->author, &t->ident, &t->uri, &t->arturl, &t->isrc};
 for(uz i= 0; i < countof(texts); ++i) keep(r, texts[i]);
 trackopt *options= room(r, track->dubcount * sizeof(*options));
 for(uz i= 0; i < track->dubcount; ++i) {
  options[i]= track->dubs[i];
  keep(r, &options[i].id);
  keep(r, &options[i].name);
 }
 t->dubs= options;
}
bool hasid(const results *r, strview id) {
 uz i= 0;
 while(i < r->count && !textequal(r->tracks[i].ident, id)) ++i;
 return i < r->count;
}
void resfree(results *r) {
 if(!r) return;
 while(r->blocks->next) {
  block *b= r->blocks;
  r->blocks= b->next;
  free(b);
 }
 if(r->cap > 8) free(r->tracks);
 free(r);
}
bool urlencode(char *output, uz cap, uz *length, strview input) {
 for(uz i= 0; i < input.size; ++i) {
  if(cap - *length < 4) return false;
  const unsigned char c= (unsigned char)input.data[i];
  *length+= (uz)sprintf(output + *length, asciiword(c) || memchr("-_.~", c, 4) ? "%c" : "%%%02X", c);
 }
 return true;
}
typedef struct progress {
 uz at;
 int step;
} progress;
static bool enough(const fetchreq *q, strview text, progress seen[2]) {
 bool all= q->htmlcount;
 for(uz i= 0; i < q->htmlcount; ++i)
  for(progress *p= &seen[i]; p->step < 2; ++p->step) {
   const char *mark= p->step ? q->htmlparts[i].close : q->htmlparts[i].open;
   const uz size= strlen(mark);
   const char *hit= memmem(text.data + p->at, text.size - p->at, mark, size);
   if(!hit) {
    if(text.size - p->at >= size) p->at= text.size - size + 1;
    all= false;
    break;
   }
   p->at= (uz)(hit - text.data) + size;
  }
 return all;
}
static webrc receive(const fetchreq *q, webconn *conn, i64 until, httpreply *r) {
 if(q->want) {
  const strview value= httpfind(&conn->head, q->want);
  snprintf(q->got, q->gotmax, "%.*s", (int)value.size, value.data);
 }
 const bool packed= httphas(&conn->head, "Content-Encoding", "gzip");
 zip z= {};
 progress seen[2]= {};
 for(;;) {
  strview part;
  const webrc rc= webstep(conn, q->check, until, &part);
  if(rc != wcbody) return rc;
  if(packed) unzip(&z, part, r);
  else replyadd(r, part);
  if(conn->head.status == 200 && enough(q, replytext(r), seen)) return wcdone;
 }
}
mstatus grab(const fetchreq *q, httpreply **body, long *httpcode, const char **why) {
 *body= nullptr;
 *httpcode= 0;
 weburl url;
 urlparse(q->url, &url);
 url.net= q->net;
 bool accept= false;
 for(uz i= 0; i < q->nheads; ++i) accept|= startsci(q->headers[i], "Accept:");
 const strview agent= q->agent.size ? q->agent : textfrom(useragent);
 char fields[512];
 snprintf(fields, sizeof(fields), "User-Agent: %.*s\r\nAccept-Encoding: gzip\r\n%s", (int)agent.size, agent.data, accept ? "" : "Accept: */*\r\n");
 const webreq ask= {.url= &url, .method= q->body.size ? "POST" : "GET", .fields= fields, .lines= q->headers, .count= q->nheads, .body= q->body};
 const i64 now= monoms(), wait= q->waitms ? q->waitms : 10000;
 httpreply *reply= calloc(1, sizeof(*reply));
 webconn *conn= nullptr;
 defer webpark(&conn);
 webrc rc= webask(&conn, &ask, q->check, now + (wait < 5000 ? wait : 5000), now + wait);
 if(rc == wcheaders) rc= receive(q, conn, now + wait, reply);
 if(rc == wcdone) {
  *httpcode= conn->head.status;
  *body= reply;
  return mediaok;
 }
 replyfree(reply);
 if(q->check && q->check->stop(q->check->ctx)) return blame(why, cancelled, "cancelled");
 if(rc == wctimeout) return blame(why, timedout, "source timed out");
 return blame(why, nonetwork, "source request failed");
}
uz searchmax, listmax;
static u64 nets;
static au64 net;
static abool down[srcslen];
bool lose(src *s, mstatus status, const char *why) {
 s->status= blame(s->why, status, why);
 return false;
}
bool unsupported(src *s, const char *why) { return lose(s, nosource, why); }
bool refused(src *s, const char *why) { return lose(s, nonetwork, why); }
static bool stopped(const void *data) {
 const src *s= data;
 return gaveup(s->cancel) || monoms() >= s->until;
}
httpreply *pull(src *s, fetchreq q, long *code) {
 httpreply *reply;
 if(!q.agent.size) q.agent= textfrom("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/150.0.0.0 Safari/537.36");
 q.check= &(webcheck){stopped, s};
 s->status= grab(&q, &reply, code, s->why);
 return reply;
}
static const char *badcode(long code) {
 switch(code) {
 case 400: return "source said 400";
 case 401: return "source said 401";
 case 403: return "source said 403";
 case 429: return "source said 429";
 case 500: return "source said 500";
 case 503: return "source said 503";
 default: return "source request failed";
 }
}
static bool blocked(long code) { return !code || code == 403 || code == 429; }
jdoc *pulljson(src *s, fetchreq q, long *code) {
 long status;
 if(!code) code= &status;
 q.v6= q.v6 && nets;
 abool *off= q.v6 ? &down[s->entry - allsrc] : nullptr;
 if(q.v6) q.waitms= 5000;
 if(q.v6 && !aload(off, relaxed)) q.net= aload(&net, relaxed);
 httpreply *reply= pull(s, q, code);
 if(q.net && blocked(*code)) {
  const u64 next= (q.net & ~nets) | ((q.net + 257) & nets);
  if(acas(&net, &q.net, next, relaxed, relaxed)) {
   q.net= next;
   logline(logdebug, s->entry->name.data, "blocked · next ipv6");
  }
  replyfree(reply);
  reply= pull(s, q, code);
 }
 if(q.v6 && blocked(*code) && !gaveup(s->cancel)) {
  const bool leaving= q.net;
  if(aswap(off, leaving, relaxed) != leaving) logline(logdebug, s->entry->name.data, leaving ? "ipv6 failed · using ipv4" : "ipv4 failed · back to ipv6");
  q.net= leaving ? 0 : aload(&net, relaxed);
  replyfree(reply);
  reply= pull(s, q, code);
 }
 if(!reply) return nullptr;
 jdoc *doc= jsontake(reply);
 if(doc && *code == 200) return doc;
 jfree(doc);
 lose(s, *code == 404 ? nomatch : nonetwork, badcode(*code));
 return nullptr;
}
void begin(src *s, loadkind kind) { s->list= resnew(kind); }
void addsong(src *s, trackref t) {
 if(!t.ident.size || !t.title.size || !t.author.size || t.lenms <= 0) return;
 if(t.author.size > 8 && !memcmp(t.author.data + t.author.size - 8, " - Topic", 8)) t.author.size-= 8;
 t.srcname= s->entry->name;
 t.seekable= true;
 if(t.isrc.size != 12) t.isrc= (strview){};
 addtrack(s->list, &t);
}
void addlist(src *s, strview name, listinfo c, bool partial) {
 c.name= name;
 c.srcname= s->entry->name;
 s->list->partial= partial;
 setlist(s->list, &c);
}
i64 clockms(strview text) {
 i64 total= 0, n= 0;
 for(uz i= 0; i < text.size; ++i) {
  const unsigned char c= asciilow((unsigned char)text.data[i]);
  if(asciinum(c)) {
   n= n * 10 + c - '0';
   continue;
  }
  total= c == ':' ? (total + n) * 60 : total + n * (c == 'h' ? 3600 : c == 'm' ? 60 : c == 's');
  n= 0;
 }
 return (total + n) * 1000;
}
void addname(char names[1024], uz *used, strview name) {
 const uz gap= *used ? 2 : 0;
 if(!name.size || name.size + gap > 1024 - *used) return;
 memcpy(names + *used, ", ", gap);
 memcpy(names + *used + gap, name.data, name.size);
 *used+= gap + name.size;
}
strview biggest(jval *images, const char *width) {
 strview best= {};
 i64 most= 0;
 uz i, n;
 jval *image;
 jarreach(images, i, n, image) {
  if(jsonint(image, width) <= most) continue;
  most= jsonint(image, width);
  best= jsonfield(image, "url");
 }
 return best;
}
bool publish(src *s, strview url, bool hls) {
 s->media->url= urlnew(url);
 s->media->hls= hls;
 return s->media->url || unsupported(s, "no public stream");
}
bool scrape(src *s, const char *url, const char *open, const char *close, char *out, uz cap) {
 long code;
 httpreply *page= pull(s, (fetchreq){.url= textfrom(url)}, &code);
 const strview found= page ? between(replytext(page), open, close) : (strview){};
 const bool ok= found.size && found.size < cap;
 if(ok) textcopyz(out, found);
 else if(page) refused(s, "source page changed");
 replyfree(page);
 return ok;
}
bool tokenget(src *s, token *t, bool renew, char out[tokenmax + 1], bool (*find)(src *s, char *out)) {
 mlock(&t->lock);
 const bool ok= (*t->text && (!renew || strcmp(t->text, out))) || find(s, t->text);
 if(ok) memcpy(out, t->text, strlen(t->text) + 1);
 munlock(&t->lock);
 return ok;
}
typedef struct lane {
 src s;
 const char *why;
 uz at, step, count;
 void (*run)(src *s, uz i, void *data);
 void *data;
} lane;
static int drive(void *data) {
 lane *l= data;
 for(; l->at < l->count; l->at+= l->step) l->run(&l->s, l->at, l->data);
 return 0;
}
void pullall(src *s, uz count, void (*run)(src *s, uz i, void *data), void *data) {
 lane lanes[8];
 thrd threads[8];
 const uz n= count < 8 ? count : 8;
 for(uz i= 0; i < n; ++i) {
  lanes[i]= (lane){.s= *s, .at= i, .step= n, .count= count, .run= run, .data= data};
  lanes[i].s.why= &lanes[i].why;
  if(i + 1 < n) thnew(&threads[i], drive, &lanes[i]);
  else drive(&lanes[i]);
 }
 for(uz i= 0; i + 1 < n; ++i) thjoin(threads[i], nullptr);
}
static mstatus finish(const src *s, bool ok) {
 if(ok) return mediaok;
 return monoms() >= s->until && !gaveup(s->cancel) ? blame(s->why, timedout, "source took too long") : s->status;
}
static mstatus srcload(const srcentry *entry, strview id, bool search, stopflag *cancel, i64 until, results **out, const char **why) {
 src s= {.entry= entry, .cancel= cancel, .until= until, .why= why, .status= nomemory, .all= search};
 if(texttake(&id, entry->prefixes[0])) search= true;
 if(search) begin(&s, loadfind);
 const mstatus status= finish(&s, search ? entry->search(&s, id) : entry->load(&s, id));
 if(status == mediaok) *out= s.list;
 else resfree(s.list);
 return status;
}
static mstatus findmedia(const srcentry *entry, strview id, u32 attempt, strview dub, stopflag *cancel, i64 until, refview *out, const char **why) {
 src s= {.entry= entry, .cancel= cancel, .until= until, .why= why, .status= nomemory, .media= out};
 const i64 begun= monoms();
 const bool ok= entry->media(&s, id, attempt, dub);
 for(strview rest= id; rest.size;) id= textsplit(&rest, ':');
 if(ok && entry->media != ytmedia) logline(logdebug, entry->name.data, "%s · %.*s · %s", out->hls ? "aac" : "mp3", (int)id.size, id.data, logms(monoms() - begun).text);
 return finish(&s, ok);
}
static bool srcsinit(const config *cfg) {
 searchmax= cfg->searchlimit;
 listmax= cfg->listlimit;
 u64 start;
 getrandom(&start, sizeof(start), 0);
 nets= cfg->nets;
 just4= nets;
 ainit(&net, (cfg->net & ~nets) | (start & nets));
 dzinit(cfg->arl, cfg->dzkey);
 if(cfg->oauth) yttoken= cfg->token;
 return ytclients(textfrom(cfg->clients));
}
const srcentry allsrc[srcslen]= {
{{"youtube", 7}, {"youtube.com", "youtu.be", "youtube-nocookie.com"}, {"ytmsearch:", "ytsearch:", "ytmradio:", "ytrec:", "ytmrec:"}, ytload, ytsongs, ytmedia},
{{"spotify", 7}, {"open.spotify.com"}, {"spsearch:", "spotify:"}, spotload, spotfind, nullptr},
{{"applemusic", 10}, {"music.apple.com"}, {"apsearch:"}, appleload, applefind, nullptr},
{{"soundcloud", 10}, {"soundcloud.com"}, {"scsearch:"}, scload, scsearch, scmedia},
{{"deezer", 6}, {"deezer.com"}, {"dzsearch:", "deezer:"}, dzload, dzfind, dzmedia},
{{"amazonmusic", 11},
 {"music.amazon.com", "music.amazon.com.br", "music.amazon.co.uk", "music.amazon.de", "music.amazon.fr", "music.amazon.it", "music.amazon.es", "music.amazon.co.jp",
  "music.amazon.in", "music.amazon.com.mx", "music.amazon.ca", "music.amazon.com.au"},
 {"amsearch:"},
 amzload,
 amzfind,
 nullptr},
{{"bandcamp", 8}, {"bandcamp.com"}, {"bcsearch:", "bandcamp:"}, bcload, bcsearch, bcmedia},
};
uz srcindex(strview name) {
 uz i= 0;
 while(i < srcslen && !textequal(allsrc[i].name, name)) ++i;
 return i;
}
static bool srcowns(const srcentry *source, strview host) {
 for(const char *const *domain= source->domains; *domain; ++domain) {
  const uz size= strlen(*domain);
  if(host.size >= size && asciieq(host.data + host.size - size, *domain, size) && (host.size == size || host.data[host.size - size - 1] == '.')) return true;
 }
 return false;
}
static void plain(strview in, char out[1025]) {
 static const char fold[]= "aaaaaaaceeeeiiiidnooooo ouuuuytsaaaaaaaceeeeiiiidnooooo ouuuuyty";
 uz n= 0;
 for(uz i= 0; i < in.size && n < 1024; ++i) {
  unsigned char c= asciilow((unsigned char)in.data[i]);
  const bool quote= c == 0xe2 && i + 1 < in.size && (unsigned char)in.data[i + 1] == 0x80;
  if(c == 0xc3 && i + 1 < in.size) c= (unsigned char)fold[in.data[++i] & 63];
  i+= quote ? 2 : c == 0xc2;
  if(asciiword(c) || (c >= 128 && c != 0xc2 && !quote)) out[n++]= (char)c;
  else if(n && out[n - 1] != ' ') out[n++]= ' ';
 }
 if(n && out[n - 1] == ' ') --n;
 out[n]= 0;
}
static bool contains(const char *text, const char *word) {
 const uz n= strlen(word);
 for(const char *p= strstr(text, word); n && p; p= strstr(p + 1, word))
  if((p == text || p[-1] == ' ') && (!p[n] || p[n] == ' ')) return true;
 return false;
}
static unsigned versions(const char *text) {
 static const char *const labels[]= {"live", "remix", "cover", "acoustic", "instrumental", "karaoke", "demo", "slowed", "sped up", "extended mix", "orchestral", "reverb"};
 unsigned flags= 0;
 for(unsigned i= 0; i < countof(labels); ++i) flags|= (unsigned)contains(text, labels[i]) << i;
 return flags;
}
static strview base(strview title) {
 for(uz i= 1; i < title.size; ++i)
  if(title.data[i] == '(' || title.data[i] == '[' || (i + 2 < title.size && !memcmp(title.data + i, " - ", 3))) return (strview){title.data, i};
 return title;
}
static strview artist(strview *names) {
 uz n= 0;
 while(n < names->size && names->data[n] != ',' && names->data[n] != '&') ++n;
 const strview one= {names->data, n};
 n+= n < names->size;
 *names= (strview){names->data + n, names->size - n};
 return one;
}
static bool credited(strview names, strview channel) {
 char ours[1025], theirs[1025];
 while(names.size) {
  plain(artist(&names), ours);
  for(strview rest= channel; *ours && rest.size;) {
   plain(artist(&rest), theirs);
   if(!strcmp(theirs, ours)) return true;
  }
 }
 return false;
}
static const trackref *bestmatch(const trackref *target, const results *found, bool exact) {
 char title[1025], author[1025], theirs[1025], channel[1025], song[1025], other[1025];
 plain(target->title, title);
 plain(base(target->title), song);
 plain(target->author, author);
 if(!strcmp(author, "unknown artist")) *author= 0;
 const unsigned version= versions(title), allowed= version | versions(author);
 const i64 slack= target->lenms > 150000 ? target->lenms / 10 : 15000;
 const trackref *best= nullptr;
 int most= -1;
 i64 nearest= i64max;
 for(uz i= 0; i < found->count; ++i) {
  const trackref *t= &found->tracks[i];
  const i64 off= llabs(target->lenms - t->lenms);
  plain(t->title, theirs);
  plain(base(t->title), other);
  plain(t->author, channel);
  const int same= *title && !strcmp(title, theirs) ? 2 : contains(theirs, title);
  const bool close= same || (*song && !version && !strcmp(song, other));
  const int by= !strcmp(author, channel) ? 3 : contains(channel, author) || credited(target->author, t->author) ? 2 : contains(theirs, author);
  if(!exact && (off > slack || (*author && !by) || !close || (same < 2 && versions(theirs) & ~allowed))) continue;
  const int score= ((by > 2 ? 2 : by) * 3 + same) * 4 + by;
  if(score < most || (score == most && off >= nearest)) continue;
  best= t;
  most= score;
  nearest= off;
 }
 return best;
}
static bool enabled[srcslen];
static unsigned first, skip;
struct playid {
 const srcentry *source;
 strview id;
 unsigned tried;
 char text[];
};
bool catinit(const config *cfg, const char **error) {
 for(strview rest= textfrom(cfg->sources); rest.size;) {
  const uz source= srcindex(texttrim(textsplit(&rest, ',')));
  *error= "unknown source in auxline.conf";
  if(source == srcslen) return false;
  enabled[source]= true;
 }
 first= cfg->playback[0] == 'd' ? 4 : 0, skip= *cfg->arl && *cfg->dzkey ? 0 : 16;
 *error= "unknown youtube client in auxline.conf";
 return srcsinit(cfg);
}
uz catnames(strview *names) {
 uz count= 0;
 for(uz i= 0; i < srcslen; ++i)
  if(enabled[i]) names[count++]= allsrc[i].name;
 return count;
}
bool cathit(strview id, const srcentry **out) {
 weburl url;
 const bool link= urlparse(id, &url);
 for(uz i= 0; i < srcslen; ++i) {
  const srcentry *s= &allsrc[i];
  bool ours= link && srcowns(s, textfrom(url.host));
  for(uz k= 0; k < countof(s->prefixes) && s->prefixes[k]; ++k) ours|= begins(id, s->prefixes[k]);
  if(!ours) continue;
  *out= s;
  return enabled[i];
 }
 return false;
}
mstatus catload(const srcentry *source, strview id, stopflag *cancel, results **out, const char **why) {
 const mstatus status= srcload(source, id, false, cancel, monoms() + 10000, out, why);
 metload((uz)(source - allsrc), status, *out && (*out)->count ? (*out)->type : loadempty);
 return status;
}
static playid *pick(const srcentry *source, strview id, unsigned tried) {
 playid *p= malloc(sizeof(*p) + id.size + 1);
 return *p= (playid){.source= source, .tried= tried}, p->id= textcopyz(p->text, id), p;
}
mstatus pickplay(const trackref *track, mstatus failed, stopflag *cancel, playid **out, const char **why) {
 unsigned tried= skip, backup= *out != nullptr;
 const uz index= srcindex(track->srcname);
 const srcentry *own= index < srcslen && enabled[index] ? &allsrc[index] : nullptr;
 if(backup) tried|= (*out)->tried, free(*out), *out= nullptr;
 else if(own && own->media && !(index == 4 && skip)) return *out= pick(own, track->ident, 1U << index), mediaok;
 else if(!own) return blame(why, nosource, "source is off");
 else *why= "no playback match", failed= nomatch;
 char query[512], code[13];
 const i64 begun= monoms();
 strview isrc= track->isrc, author= textis(track->author, "unknown artist") ? (strview){} : track->author;
 if(!isrc.size && textis(track->srcname, "spotify") && ((enabled[0] && !(tried & 1)) || (enabled[4] && !(tried & 16)))) isrc= spotisrc(track->ident, cancel, code);
 mstatus status= failed;
 for(uz i= 0, at= first; i < 2 && !gaveup(cancel); ++i, at= 4 - at) {
  if(tried & 1U << at || !enabled[at]) continue;
  tried|= 1U << at;
  const srcentry *source= &allsrc[at];
  if(backup) logline(logwarn, track->srcname.data, "%s · trying %s", *why, source->name.data);
  const trackref *match= nullptr;
  for(uz q= isrc.size ? 0 : 1; q < 2 && !match && !gaveup(cancel); ++q) {
   results *found= nullptr;
   if(q) snprintf(query, sizeof(query), "%.*s %.*s", (int)author.size, author.data, (int)track->title.size, track->title.data);
   else snprintf(query, sizeof(query), at ? "deezer:track/isrc:%.*s" : "ytsearch:%.*s", (int)isrc.size, isrc.data);
   status= srcload(source, textfrom(query), q != 0, cancel, monoms() + (q ? 20000 : 10000), &found, why);
   if(status == mediaok) match= bestmatch(track, found, !q);
   if(match) *out= pick(source, match->ident, tried);
   if(match && !backup) logline(logdebug, track->srcname.data, "match · %s · %s · %s", source->name.data, match->ident.data, logms(monoms() - begun).text);
   resfree(found);
  }
  if(match) return status;
  if(status == mediaok) status= blame(why, nomatch, "no playback match");
 }
 return status;
}
mstatus playsrc(const playid *id, u32 attempt, stopflag *cancel, strview dub, mediain **out, const char **why) {
 refview media= {};
 const mstatus status= findmedia(id->source, id->id, attempt, dub, cancel, monoms() + 10000, &media, why);
 if(status != mediaok) return status;
 *out= media.hls ? hlsstart(media.url) : openhttp(media.url);
 (*out)->cancel= cancel;
 if(media.stripe[0]) *out= wrapstrip(*out, textfrom(media.stripe), media.dzkey);
 return mediaok;
}
