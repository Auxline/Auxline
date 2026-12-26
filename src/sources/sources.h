// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/fetch/results.h"
#include "../protocol/writer.h"
#include "fetch.h"
#include "html.h"
#include "json.h"
#include <threads.h>
static inline strview urlhost(strview *url) {
 if(!takeci(url, "https://") && !takeci(url, "http://")) return (strview){};
 return textsplit(url, '/');
}
static inline strview urlpath(strview *rest) {
 strview query = textsplit(rest, '#'), path = textsplit(&query, '?');
 *rest = query;
 if(path.size && path.data[path.size - 1] == '/') --path.size;
 return path;
}
static constexpr size_t srcslen = 7, tokenmax = 4096;
extern size_t searchmax, listmax;
struct config;
typedef struct refview {
 strview url;
 bool hls;
 char stripe[24], dzkey[17];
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
