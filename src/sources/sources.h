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
static constexpr size_t sourceslen = 7, tokenmax = 4096;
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
 mediastatus status;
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
extern const srcentry allsources[sourceslen];
size_t sourceindex(strview name);
bool sourceowns(const srcentry *source, strview host);
bool sourcesinit(const struct config *cfg);
mediastatus sourceload(const srcentry *entry, strview id, bool search, stopflag *cancel, int64_t until, results **out, const char **why);
mediastatus findmedia(const srcentry *entry, strview id, uint32_t attempt, strview dub, stopflag *cancel, int64_t until, refview *out, const char **why);
bool lose(src *s, mediastatus status, const char *why);
bool unsupported(src *s, const char *why);
bool refused(src *s, const char *why);
[[nodiscard]] httpreply *pull(src *s, fetchreq q, long *code);
[[nodiscard]] yyjson_doc *pulljson(src *s, fetchreq q, long *code);
bool begin(src *s, loadkind kind);
bool addsong(src *s, trackref t);
bool addlist(src *s, strview name, listinfo c, bool partial);
int64_t clock_ms(strview text);
void addname(char names[1024], size_t *used, strview name);
strview biggest(yyjson_val *images, const char *width);
bool publish(src *s, strview url, bool hls);
bool scrape(src *s, const char *url, const char *open, const char *close, char *out, size_t cap);
bool tokenget(src *s, token *t, bool renew, char out[tokenmax + 1], bool (*find)(src *s, char *out));
void pullall(src *s, size_t count, void (*run)(src *s, size_t i, void *data), void *data);
bool spotifyload(src *s, strview id);
bool spotifysearch(src *s, strview query);
strview spotifyisrc(strview id, stopflag *cancel, char isrc[13]);
bool appleload(src *s, strview id);
bool applesearch(src *s, strview query);
bool scload(src *s, strview id);
bool scsearch(src *s, strview query);
bool scmedia(src *s, strview id, uint32_t attempt, strview dub);
bool deezerload(src *s, strview id);
bool deezersearch(src *s, strview query);
bool deezermedia(src *s, strview id, uint32_t attempt, strview dub);
void deezerinit(const char *arl, const char *key);
bool amazonload(src *s, strview id);
bool amazonsearch(src *s, strview query);
bool bcload(src *s, strview id);
bool bcsearch(src *s, strview query);
bool bcmedia(src *s, strview id, uint32_t attempt, strview dub);
bool ytload(src *s, strview id);
bool ytsongs(src *s, strview query);
bool ytmedia(src *s, strview id, uint32_t attempt, strview dub);
