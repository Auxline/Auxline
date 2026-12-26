// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/fetch/results.h"
#include "../protocol/writer.h"
#include "fetch.h"
#include "json.h"
#include <threads.h>
[[nodiscard]] static inline const char *htmlfind(strview text, const char *needle) { return memmem(text.data, text.size, needle, strlen(needle)); }
static inline strview after(strview text, const char *mark) {
 const char *at= htmlfind(text, mark);
 if(!at) return (strview){};
 at+= strlen(mark);
 return (strview){at, text.size - (size_t)(at - text.data)};
}
static inline strview between(strview text, const char *open, const char *close) {
 const strview rest= after(text, open);
 const char *end= htmlfind(rest, close);
 return end ? (strview){rest.data, (size_t)(end - rest.data)} : (strview){};
}
static inline strview unhtml(strview in, char *out, size_t cap) {
 static const struct {
  const char *name;
  char code;
 } names[]= {{"amp", '&'}, {"quot", '"'}, {"apos", '\''}, {"lt", '<'}, {"gt", '>'}, {"nbsp", ' '}};
 size_t n= 0;
 for(size_t i= 0; i < in.size && n + 4 < cap; ++i) {
  const char *end= in.data[i] == '&' ? memchr(in.data + i, ';', in.size - i < 12 ? in.size - i : 12) : nullptr;
  uint64_t code= 0;
  if(end) {
   strview name= {in.data + i + 1, (size_t)(end - in.data) - i - 1};
   for(size_t k= 0; k < _Countof(names); ++k)
    if(textis(name, names[k].name)) code= (uint64_t)names[k].code;
   if(texttake(&name, "#")) {
    const bool hex= takeci(&name, "x");
    asciiuint(name.data, name.size, hex ? 16 : 10, 0x10ffff, &code);
   }
  }
  if(!code) {
   out[n++]= in.data[i];
   continue;
  }
  i= (size_t)(end - in.data);
  n= (size_t)(utf8(out + n, (uint32_t)code) - out);
 }
 return (strview){out, n};
}
static inline strview urlhost(strview *url) {
 if(!takeci(url, "https://") && !takeci(url, "http://")) return (strview){};
 return textsplit(url, '/');
}
static inline strview urlpath(strview *rest) {
 strview query= textsplit(rest, '#'), path= textsplit(&query, '?');
 *rest= query;
 if(path.size && path.data[path.size - 1] == '/') --path.size;
 return path;
}
static constexpr size_t srcslen= 7, tokenmax= 4096;
extern size_t searchmax, listmax, dzcount;
struct config;
typedef struct refview {
 weburl *url;
 const char *dzkey;
 bool hls;
 char stripe[24];
} refview;
typedef struct src {
 const struct srcentry *entry;
 stopflag *cancel;
 int64_t until;
 const char **why;
 mstatus status;
 bool all;
 results *list;
 refview *media;
} src;
typedef struct srcentry {
 strview name;
 const char *domains[13], *prefixes[6];
 bool (*load)(src *s, strview id);
 bool (*search)(src *s, strview query);
 bool (*media)(src *s, strview id, uint32_t attempt, strview dub);
} srcentry;
typedef struct token {
 mtx_t lock;
 char text[tokenmax + 1];
} token;
extern const srcentry allsrc[srcslen];
size_t srcindex(strview name);
bool srcowns(const srcentry *source, strview host);
bool srcsinit(const struct config *cfg);
mstatus srcload(const srcentry *entry, strview id, bool search, stopflag *cancel, int64_t until, results **out, const char **why);
mstatus findmedia(const srcentry *entry, strview id, uint32_t attempt, strview dub, stopflag *cancel, int64_t until, refview *out, const char **why);
bool lose(src *s, mstatus status, const char *why);
bool unsupported(src *s, const char *why);
bool refused(src *s, const char *why);
[[nodiscard]] httpreply *pull(src *s, fetchreq q, long *code);
[[nodiscard]] jdoc *pulljson(src *s, fetchreq q, long *code);
void begin(src *s, loadkind kind);
void addsong(src *s, trackref t);
void addlist(src *s, strview name, listinfo c, bool partial);
int64_t clockms(strview text);
void addname(char names[1024], size_t *used, strview name);
strview biggest(jval *images, const char *width);
bool publish(src *s, strview url, bool hls);
bool scrape(src *s, const char *url, const char *open, const char *close, char *out, size_t cap);
bool tokenget(src *s, token *t, bool renew, char out[tokenmax + 1], bool (*find)(src *s, char *out));
void pullall(src *s, size_t count, void (*run)(src *s, size_t i, void *data), void *data);
bool spotload(src *s, strview id);
bool spotfind(src *s, strview query);
strview spotisrc(strview id, stopflag *cancel, char isrc[13]);
bool appleload(src *s, strview id);
bool applefind(src *s, strview query);
bool scload(src *s, strview id);
bool scsearch(src *s, strview query);
bool scmedia(src *s, strview id, uint32_t attempt, strview dub);
bool dzload(src *s, strview id);
bool dzfind(src *s, strview query);
bool dzmedia(src *s, strview id, uint32_t attempt, strview dub);
void dzinit(const char *arl, const char *key);
bool amzload(src *s, strview id);
bool amzfind(src *s, strview query);
bool bcload(src *s, strview id);
bool bcsearch(src *s, strview query);
bool bcmedia(src *s, strview id, uint32_t attempt, strview dub);
bool ytload(src *s, strview id);
bool ytsongs(src *s, strview query);
bool ytmedia(src *s, strview id, uint32_t attempt, strview dub);
