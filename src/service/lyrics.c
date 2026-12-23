// SPDX-License-Identifier: Apache-2.0
#include "../protocol/encoded.h"
#include "../sources/fetch.h"
#include "ascii.h"
#include "grow.h"
#include "json.h"
#include "log.h"
#include "service.h"
#include "webcurl.h"
#include <stdio.h>
typedef struct lyricsline {
 int64_t time;
 const char *text;
 size_t at, size;
} lyricsline;
typedef struct lyrics {
 json body;
 lyricsline *lines;
 size_t count;
} lyrics;
typedef struct lyricsjob {
 job job;
 Service *service;
 wsreply *reply;
 uint64_t id;
 int64_t length_ms, wait_ms;
 unsigned status;
 lyrics data;
 char url[2048], song[2048];
} lyricsjob;
typedef struct livelyrics {
 uint64_t rev, id;
 lyrics data;
 size_t line;
 bool told;
} livelyrics;
static void clear(lyrics *l) {
 free(l->body.data);
 free(l->lines);
 *l = (lyrics){};
}
void lyricsfree(livelyrics *live) {
 if(live) clear(&live->data);
 free(live);
}
static bool stamp(const char **at, int64_t *time) {
 char *end;
 if(**at != '[' || !asciidigit((unsigned char)at[0][1])) return false;
 const long minutes = strtol(*at + 1, &end, 10);
 if(*end != ':') return false;
 const double seconds = strtod(end + 1, &end);
 if(*end != ']') return false;
 *time = minutes * 60000 + (int64_t)(seconds * 1000 + 0.5);
 *at = end + 1;
 return true;
}
static int earlier(const void *a, const void *b) {
 const lyricsline *l = a, *r = b;
 return l->time != r->time ? (l->time > r->time) - (l->time < r->time) : (l->text > r->text) - (l->text < r->text);
}
static bool split(lyrics *out, const char *text, int64_t length_ms) {
 size_t cap = 0;
 while(*text) {
  const size_t first = out->count;
  for(int64_t time; stamp(&text, &time);) {
   if(out->count == cap) {
    lyricsline *lines = growarray(out->lines, &cap, cap + 1, 32, sizeof(*lines));
    if(!lines) return false;
    out->lines = lines;
   }
   out->lines[out->count++] = (lyricsline){.time = time};
  }
  text += strspn(text, " ");
  const size_t size = strcspn(text, "\r\n");
  for(size_t i = first; i < out->count; ++i) {
   out->lines[i].text = text;
   out->lines[i].size = size;
  }
  text += size;
  text += strspn(text, "\r\n");
 }
 qsort(out->lines, out->count, sizeof(*out->lines), earlier);
 while(out->count && out->lines[out->count - 1].time > length_ms) --out->count;
 return true;
}
static unsigned format(lyrics *out, yyjson_val *root, int64_t length_ms) {
 yyjson_val *plain = yyjson_obj_get(root, "plainLyrics");
 const char *synced = yyjson_get_str(yyjson_obj_get(root, "syncedLyrics"));
 if(!yyjson_is_obj(root) || (synced && !split(out, synced, length_ms))) return 502;
 if(yyjson_get_bool(yyjson_obj_get(root, "instrumental")) || (!out->count && !yyjson_get_len(plain))) return 204;
 json *b = &out->body;
 add(b, "{\"sourceName\":\"lrclib\",\"provider\":\"lrclib\",\"text\":");
 if(yyjson_is_str(plain)) quote(b, jsontext(plain));
 else add(b, "null");
 add(b, ",\"lines\":[");
 for(size_t i = 0; i < out->count; ++i) {
  lyricsline *l = &out->lines[i];
  if(i) add(b, ",");
  l->at = b->size;
  add(b, "{\"timestamp\":%" PRId64 ",\"duration\":%" PRId64 ",\"line\":", l->time, (i + 1 < out->count ? l[1].time : length_ms) - l->time);
  quote(b, (strview){l->text, l->size});
  add(b, ",\"plugin\":{}}");
  l->size = b->size - l->at;
 }
 add(b, "],\"plugin\":{}}");
 return b->data ? 200 : 502;
}
static bool stopping(void *s) { return atomic_load_explicit(&((Service *)s)->stopping, memory_order_relaxed); }
static void work(job *j) {
 lyricsjob *l = (lyricsjob *)j;
 const strview app = textfrom("Lrclib-App-Id: pkXsiZ-nVM17wsgIsb2it7LSNKO4fW9Tgal983Yusfg");
 const int64_t begun = mono_ms();
 char retry[16] = "";
 httpreply *body = nullptr;
 long code = 0;
 const char *why;
 const mediastatus rc = grab(&(fetchreq){.url = textfrom(l->url),
                                         .agent = textfrom(useragent),
                                         .timeout_ms = 4000,
                                         .headers = &app,
                                         .headercount = 1,
                                         .stop = stopping,
                                         .stoparg = l->service,
                                         .want = "Retry-After",
                                         .got = retry,
                                         .gotmax = sizeof(retry)},
                             &body, &code, &why);
 l->status = code == 404 ? 204 : 502;
 if(code == 429 || code == 503) {
  uint64_t seconds = 60;
  asciiuint(retry, strlen(retry), 10, UINT32_MAX, &seconds);
  l->wait_ms = mono_ms() + (int64_t)seconds * 1000;
  l->status = 503;
 }
 if(rc == mediaok && code == 200) {
  yyjson_doc *doc = yyjson_read((const char *)body->data, body->size, 0);
  l->status = format(&l->data, yyjson_doc_get_root(doc), l->length_ms);
  yyjson_doc_free(doc);
 }
 replyfree(body);
 if(l->status > 500) logline(logwarn, "lyrics", "lrclib · %s · failed · %s", l->song, log_ms(mono_ms() - begun).text);
}
static void answer(wsreply *reply, unsigned status, const json *body) {
 replysend(reply, status, "application/json",
           status == 200 ? jsonview(body) : textfrom(status == 400 ? "{\"error\":\"invalid encoded track\"}" : "{\"error\":\"lyrics provider unavailable\"}"));
}
static void done(job *j) {
 lyricsjob *l = (lyricsjob *)j;
 Service *s = l->service;
 if(l->wait_ms > s->lyricswait) s->lyricswait = l->wait_ms;
 if(l->reply) answer(l->reply, l->status, &l->data.body);
 for(player *p = s->players; p; p = p->next) {
  if(!p->lyrics || p->lyrics->id != l->id) continue;
  p->lyrics->id = UINT64_MAX;
  p->lyrics->data = l->data;
  l->data = (lyrics){};
 }
 clear(&l->data);
 free(l);
}
static unsigned start(Service *s, const trackref *t, wsreply *reply, uint64_t *id) {
 if(t->stream || !t->title.size || !t->author.size || t->length_ms < 1000 || t->length_ms > 3'600'000) return 204;
 lyricsjob *l = mono_ms() < s->lyricswait ? nullptr : malloc(sizeof(*l));
 if(!l) return 503;
 *l = (lyricsjob){.job = {.work = work, .done = done}, .service = s, .reply = reply, .id = *id = ++s->lyricsids, .length_ms = t->length_ms, .status = 503};
 strview author = t->author;
 if(author.size > 8 && !memcmp(author.data + author.size - 8, " - Topic", 8)) author.size -= 8;
 size_t n = (size_t)snprintf(l->url, sizeof(l->url), "https://lrclib.net/api/get?duration=%" PRId64 "&track_name=", (t->length_ms + 500) / 1000);
 const bool ok = urlencode(l->url, sizeof(l->url) - 16, &n, t->title);
 memcpy(l->url + n, "&artist_name=", 14);
 n += 13;
 if(!ok || !urlencode(l->url, sizeof(l->url), &n, author)) {
  free(l);
  return 204;
 }
 snprintf(l->song, sizeof(l->song), "%.*s · %.*s", (int)author.size, author.data, (int)t->title.size, t->title.data);
 jobadd(s, &l->job);
 return 200;
}
void lyricsload(Service *s, const wsreq *req, wsreply *reply) {
 char text[16384];
 strview encoded;
 uint64_t id;
 trackref *track = querytext(req->query, "track", text, sizeof(text), &encoded) ? trackdecode(encoded) : nullptr;
 const unsigned status = track ? start(s, track, reply, &id) : 400;
 if(status != 200) answer(reply, status, nullptr);
 free(track);
}
unsigned lyricssub(Service *s, player *p, bool on) {
 if(!on) {
  lyricsfree(p->lyrics);
  p->lyrics = nullptr;
  decklyric(p->deck, INT64_MAX);
 } else if(!p->lyrics) {
  p->lyrics = calloc(1, sizeof(*p->lyrics));
  servicewake(s);
 }
 return !on || p->lyrics ? 204 : 500;
}
static size_t lineat(const lyrics *l, int64_t position) {
 size_t n = 0;
 while(n < l->count && l->lines[n].time <= position) ++n;
 return n - 1;
}
static void tell(Service *s, const player *p, size_t line, bool skipped) {
 const lyrics *l = &p->lyrics->data;
 json b = {};
 add(&b, "{\"op\":\"event\",\"type\":\"Lyrics%sEvent\",\"guildId\":\"%s\"", line != SIZE_MAX ? "Line" : l->count ? "Found" : "NotFound", p->now->guild);
 if(line != SIZE_MAX) {
  add(&b, ",\"lineIndex\":%zu,\"skipped\":%s,\"line\":", line, yes(skipped));
  raw(&b, (strview){l->body.data + l->lines[line].at, l->lines[line].size});
 } else if(l->count) {
  add(&b, ",\"lyrics\":");
  raw(&b, jsonview(&l->body));
 }
 add(&b, "}");
 deliver(s, p->owner, &b);
}
void lyricstick(Service *s) {
 for(player *p = s->players; p; p = p->next) {
  livelyrics *l = p->lyrics;
  if(!l) continue;
  const plr *now = p->now;
  const uint64_t rev = now->track ? now->srcrev : 0;
  if(l->rev != rev || !p->owner->connection) decklyric(p->deck, INT64_MAX);
  if(l->rev != rev) {
   clear(&l->data);
   *l = (livelyrics){.rev = rev, .line = SIZE_MAX};
  }
  if(rev && !l->id && start(s, &now->track->view, nullptr, &l->id) != 200) l->id = UINT64_MAX;
  if(l->id != UINT64_MAX) continue;
  if(!p->owner->connection) {
   l->told = false;
   l->line = SIZE_MAX;
   continue;
  }
  if(!l->told) tell(s, p, SIZE_MAX, false);
  l->told = true;
  int64_t at = now->position_ms;
  if(!l->data.count || (p->deck && !deckpos(p->deck, now->trackgen, &at))) continue;
  const size_t line = lineat(&l->data, at), next = line + 1;
  if(line != l->line && line != SIZE_MAX) tell(s, p, line, line != l->line + 1);
  l->line = line;
  decklyric(p->deck, next < l->data.count ? l->data.lines[next].time : INT64_MAX);
 }
}
