// SPDX-License-Identifier: Apache-2.0
#include "config.h"
#include "log.h"
#include "media.h"
#include "sources.h"
#include "youtube/youtube.h"
#include <openssl/rand.h>
#include <stdatomic.h>
size_t searchmax, listmax;
static uint64_t nets;
static atomic_uint_least64_t net;
static atomic_bool down[sourceslen];
bool lose(src *s, mediastatus status, const char *why) {
 s->status = blame(s->why, status, why);
 return false;
}
bool unsupported(src *s, const char *why) { return lose(s, nosource, why); }
bool refused(src *s, const char *why) { return lose(s, nonetwork, why); }
static bool stopped(void *data) {
 const src *s = data;
 return gaveup(s->cancel) || mono_ms() >= s->until;
}
httpreply *pull(src *s, fetchreq q, long *code) {
 httpreply *reply;
 if(!q.agent.size) q.agent = textfrom("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/150.0.0.0 Safari/537.36");
 q.stop = stopped;
 q.stoparg = s;
 s->status = grab(&q, &reply, code, s->why);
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
yyjson_doc *pulljson(src *s, fetchreq q, long *code) {
 long status;
 if(!code) code = &status;
 q.v6 = q.v6 && nets;
 atomic_bool *off = q.v6 ? &down[s->entry - allsources] : nullptr;
 if(q.v6) q.timeout_ms = 5000;
 if(q.v6 && !atomic_load_explicit(off, memory_order_relaxed)) q.net = atomic_load_explicit(&net, memory_order_relaxed);
 httpreply *reply = pull(s, q, code);
 if(q.net && blocked(*code)) {
  const uint64_t next = (q.net & ~nets) | ((q.net + 257) & nets);
  if(atomic_compare_exchange_strong_explicit(&net, &q.net, next, memory_order_relaxed, memory_order_relaxed)) {
   q.net = next;
   logline(logdebug, s->entry->name.data, "blocked · next ipv6");
  }
  replyfree(reply);
  reply = pull(s, q, code);
 }
 if(q.v6 && blocked(*code) && !gaveup(s->cancel)) {
  const bool leaving = q.net;
  if(atomic_exchange_explicit(off, leaving, memory_order_relaxed) != leaving)
   logline(logdebug, s->entry->name.data, leaving ? "ipv6 failed · using ipv4" : "ipv4 failed · back to ipv6");
  q.net = leaving ? 0 : atomic_load_explicit(&net, memory_order_relaxed);
  replyfree(reply);
  reply = pull(s, q, code);
 }
 if(!reply) return nullptr;
 yyjson_doc *doc = jsontake(reply);
 if(doc && *code == 200) return doc;
 yyjson_doc_free(doc);
 lose(s, *code == 404 ? nomatch : nonetwork, badcode(*code));
 return nullptr;
}
bool begin(src *s, loadkind kind) {
 s->list = resultsnew(kind);
 return s->list || lose(s, nomemory, "out of memory");
}
bool addsong(src *s, trackref t) {
 if(!t.identifier.size || !t.title.size || !t.author.size || t.length_ms <= 0) return true;
 if(t.author.size > 8 && !memcmp(t.author.data + t.author.size - 8, " - Topic", 8)) t.author.size -= 8;
 t.sourcename = s->entry->name;
 t.seekable = true;
 if(t.isrc.size != 12) t.isrc = (strview){};
 if(!textstarts(t.artworkurl, "https://")) t.artworkurl = (strview){};
 return addtrack(s->list, &t) || lose(s, nomemory, "out of memory");
}
bool addlist(src *s, strview name, listinfo c, bool partial) {
 c.name = name;
 c.sourcename = s->entry->name;
 if(!textstarts(c.artworkurl, "https://")) c.artworkurl = (strview){};
 s->list->partial = partial;
 return setlist(s->list, &c) || lose(s, nomemory, "out of memory");
}
int64_t clock_ms(strview text) {
 int64_t total = 0, n = 0;
 for(size_t i = 0; i < text.size && total < 10'000'000 && n < 10'000'000; ++i) {
  const unsigned char c = asciilower((unsigned char)text.data[i]);
  if(asciidigit(c)) {
   n = n * 10 + c - '0';
   continue;
  }
  total = c == ':' ? (total + n) * 60 : total + n * (c == 'h' ? 3600 : c == 'm' ? 60 : c == 's');
  n = 0;
 }
 return (total + n) * 1000;
}
void addname(char names[1024], size_t *used, strview name) {
 const size_t gap = *used ? 2 : 0;
 if(!name.size || name.size + gap > 1024 - *used) return;
 memcpy(names + *used, ", ", gap);
 memcpy(names + *used + gap, name.data, name.size);
 *used += gap + name.size;
}
strview biggest(yyjson_val *images, const char *width) {
 strview best = {};
 int64_t most = 0;
 size_t i, n;
 yyjson_val *image;
 yyjson_arr_foreach(images, i, n, image) {
  if(jsonint(image, width) <= most) continue;
  most = jsonint(image, width);
  best = jsonfield(image, "url");
 }
 return best;
}
bool publish(src *s, strview url, bool hls) {
 char *copy = url.size ? malloc(url.size + 1) : nullptr;
 if(!copy) return url.size ? lose(s, nomemory, "out of memory") : unsupported(s, "no public stream");
 s->media->url = textcopyz(copy, url);
 s->media->hls = hls;
 return true;
}
bool scrape(src *s, const char *url, const char *open, const char *close, char *out, size_t cap) {
 long code;
 httpreply *page = pull(s, (fetchreq){.url = textfrom(url)}, &code);
 const strview found = page ? between(replytext(page), open, close) : (strview){};
 const bool ok = found.size && found.size < cap;
 if(ok) textcopyz(out, found);
 else if(page) refused(s, "source page changed");
 replyfree(page);
 return ok;
}
bool tokenget(src *s, token *t, bool renew, char out[tokenmax + 1], bool (*find)(src *s, char *out)) {
 mtx_lock(&t->lock);
 const bool ok = (*t->text && (!renew || strcmp(t->text, out))) || find(s, t->text);
 if(ok) memcpy(out, t->text, strlen(t->text) + 1);
 mtx_unlock(&t->lock);
 return ok;
}
typedef struct lane {
 src s;
 const char *why;
 size_t at, step, count;
 void (*run)(src *s, size_t i, void *data);
 void *data;
} lane;
static int drive(void *data) {
 lane *l = data;
 for(; l->at < l->count; l->at += l->step) l->run(&l->s, l->at, l->data);
 return 0;
}
void pullall(src *s, size_t count, void (*run)(src *s, size_t i, void *data), void *data) {
 lane lanes[8];
 thrd_t threads[8];
 const size_t n = count < 8 ? count : 8;
 size_t started = 0;
 for(size_t i = 0; i < n; ++i) {
  lanes[i] = (lane){.s = *s, .at = i, .step = n, .count = count, .run = run, .data = data};
  lanes[i].s.why = &lanes[i].why;
  if(i + 1 == n || thrd_create(&threads[started], drive, &lanes[i]) != thrd_success) drive(&lanes[i]);
  else ++started;
 }
 for(size_t i = 0; i < started; ++i) thrd_join(threads[i], nullptr);
}
static mediastatus finish(const src *s, bool ok) {
 if(ok) return mediaok;
 return mono_ms() >= s->until && !gaveup(s->cancel) ? blame(s->why, timedout, "source took too long") : s->status;
}
mediastatus sourceload(const srcentry *entry, strview id, bool search, stopflag *cancel, int64_t until, results **out, const char **why) {
 src s = {.entry = entry, .cancel = cancel, .until = until, .why = why, .status = nomemory, .all = search};
 if(texttake(&id, entry->prefixes[0])) search = true;
 const mediastatus status = finish(&s, search ? begin(&s, loadsearch) && entry->search(&s, id) : entry->load(&s, id));
 if(status == mediaok) *out = s.list;
 else resultsfree(s.list);
 return status;
}
mediastatus findmedia(const srcentry *entry, strview id, uint32_t attempt, strview dub, stopflag *cancel, int64_t until, refview *out, const char **why) {
 src s = {.entry = entry, .cancel = cancel, .until = until, .why = why, .status = nomemory, .media = out};
 const int64_t begun = mono_ms();
 const bool ok = entry->media(&s, id, attempt, dub);
 for(strview rest = id; rest.size;) id = textsplit(&rest, ':');
 if(ok && entry->media != ytmedia) logline(logdebug, entry->name.data, "%s · %.*s · %s", out->hls ? "aac" : "mp3", (int)id.size, id.data, log_ms(mono_ms() - begun).text);
 return finish(&s, ok);
}
bool sourcesinit(const config *cfg) {
 searchmax = cfg->searchlimit;
 listmax = cfg->listlimit;
 uint64_t start;
 RAND_bytes((uint8_t *)&start, sizeof(start));
 nets = cfg->nets;
 just4 = nets;
 atomic_init(&net, (cfg->net & ~nets) | (start & nets));
 return deezerinit(cfg->arl, cfg->dzkey), ytconfigure(textfrom(cfg->clients), cfg->oauth ? cfg->token : "");
}
const srcentry allsources[sourceslen] = {
{{"youtube", 7}, {"youtube.com", "youtu.be", "youtube-nocookie.com"}, {"ytmsearch:", "ytsearch:", "ytmartist:", "ytmradio:", "ytrec:", "ytmrec:"}, ytload, ytsongs, ytmedia},
{{"spotify", 7}, {"open.spotify.com"}, {"spsearch:", "spotify:"}, spotifyload, spotifysearch, nullptr},
{{"applemusic", 10}, {"music.apple.com"}, {"apsearch:"}, appleload, applesearch, nullptr},
{{"soundcloud", 10}, {"soundcloud.com"}, {"scsearch:"}, scload, scsearch, scmedia},
{{"deezer", 6}, {"deezer.com"}, {"dzsearch:", "deezer:"}, deezerload, deezersearch, deezermedia},
{{"amazonmusic", 11},
 {"music.amazon.com", "music.amazon.com.br", "music.amazon.co.uk", "music.amazon.de", "music.amazon.fr", "music.amazon.it", "music.amazon.es", "music.amazon.co.jp",
  "music.amazon.in", "music.amazon.com.mx", "music.amazon.ca", "music.amazon.com.au"},
 {"amsearch:"},
 amazonload,
 amazonsearch,
 nullptr},
{{"bandcamp", 8}, {"bandcamp.com"}, {"bcsearch:", "bandcamp:"}, bcload, bcsearch, bcmedia},
};
size_t sourceindex(strview name) {
 size_t i = 0;
 while(i < sourceslen && !textequal(allsources[i].name, name)) ++i;
 return i;
}
bool sourceowns(const srcentry *source, strview host) {
 for(const char *const *domain = source->domains; *domain; ++domain) {
  const size_t size = strlen(*domain);
  if(host.size >= size && asciieq(host.data + host.size - size, *domain, size) && (host.size == size || host.data[host.size - size - 1] == '.')) return true;
 }
 return false;
}
