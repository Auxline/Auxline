// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "codec/codec.h"
#include "json.h"
typedef struct config {
 const char *host, *password, *playback, *sources, *clients, *token, *arl, *dzkey;
 unsigned port, searchlimit, listlimit, bitrate, fade, filters;
 u64 net, nets;
 bool oauth, lyrics;
 loglevel level;
} config;
typedef enum loadkind { loadempty, loadtrack, loadfind, loadlist } loadkind;
typedef struct listinfo {
 const char *kind;
 bool hastotal, haslen;
 strview name, ident, uri, arturl, author, authorurl, srcname;
 u64 alltracks, knownms;
} listinfo;
typedef struct results {
 loadkind type;
 bool partial;
 i32 selected;
 trackref *tracks;
 uz count, cap;
 listinfo list;
 struct block *blocks;
} results;
bool hasid(const results *r, strview id);
void resfree(results *r);
[[nodiscard]] mediain *openhttp(weburl *url);
[[nodiscard]] mediain *wrapstrip(mediain *inner, strview id, const char *master);
[[nodiscard]] mediain *hlsstart(weburl *url);
typedef struct htmlpart { const char *open, *close; } htmlpart;
typedef struct fetchreq {
 strview url, agent, body;
 const strview *headers;
 uz nheads;
 u64 net;
 bool v6;
 u32 waitms;
 const webcheck *check;
 const char *want;
 char *got;
 uz gotmax;
 const htmlpart *htmlparts;
 uz htmlcount;
} fetchreq;
bool urlencode(char *output, uz cap, uz *length, strview input);
mstatus grab(const fetchreq *request, httpreply **body, long *httpcode, const char **why);
[[nodiscard]] static inline const char *htmlfind(strview text, const char *needle) { return memmem(text.data, text.size, needle, strlen(needle)); }
static inline strview after(strview text, const char *mark) {
 const char *at= htmlfind(text, mark);
 if(!at) return (strview){};
 at+= strlen(mark);
 return (strview){at, text.size - (uz)(at - text.data)};
}
static inline strview between(strview text, const char *open, const char *close) {
 const strview rest= after(text, open);
 const char *end= htmlfind(rest, close);
 return end ? (strview){rest.data, (uz)(end - rest.data)} : (strview){};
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
static constexpr uz srcslen= 7, tokenmax= 4096;
extern uz searchmax, listmax, dzcount;
typedef struct refview {
 weburl *url;
 const char *dzkey;
 bool hls;
 char stripe[24];
} refview;
typedef struct src {
 const struct srcentry *entry;
 stopflag *cancel;
 i64 until;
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
 bool (*media)(src *s, strview id, u32 attempt, strview dub);
} srcentry;
typedef struct token {
 mutex lock;
 char text[tokenmax + 1];
} token;
extern const srcentry allsrc[srcslen];
uz srcindex(strview name);
bool lose(src *s, mstatus status, const char *why);
bool unsupported(src *s, const char *why);
bool refused(src *s, const char *why);
[[nodiscard]] httpreply *pull(src *s, fetchreq q, long *code);
[[nodiscard]] jdoc *pulljson(src *s, fetchreq q, long *code);
void begin(src *s, loadkind kind);
void addsong(src *s, trackref t);
void addlist(src *s, strview name, listinfo c, bool partial);
i64 clockms(strview text);
void addname(char names[1024], uz *used, strview name);
strview biggest(jval *images, const char *width);
bool publish(src *s, strview url, bool hls);
bool scrape(src *s, const char *url, const char *open, const char *close, char *out, uz cap);
bool tokenget(src *s, token *t, bool renew, char out[tokenmax + 1], bool (*find)(src *s, char *out));
void pullall(src *s, uz count, void (*run)(src *s, uz i, void *data), void *data);
bool spotload(src *s, strview id);
bool spotfind(src *s, strview query);
strview spotisrc(strview id, stopflag *cancel, char isrc[13]);
bool appleload(src *s, strview id);
bool applefind(src *s, strview query);
bool scload(src *s, strview id);
bool scsearch(src *s, strview query);
bool scmedia(src *s, strview id, u32 attempt, strview dub);
bool dzload(src *s, strview id);
bool dzfind(src *s, strview query);
bool dzmedia(src *s, strview id, u32 attempt, strview dub);
void dzinit(const char *arl, const char *key);
bool amzload(src *s, strview id);
bool amzfind(src *s, strview query);
bool bcload(src *s, strview id);
bool bcsearch(src *s, strview query);
bool bcmedia(src *s, strview id, u32 attempt, strview dub);
bool ytload(src *s, strview id);
bool ytsongs(src *s, strview query);
bool ytmedia(src *s, strview id, u32 attempt, strview dub);
bool catinit(const config *cfg, const char **error);
uz catnames(strview *names);
bool cathit(strview id, const srcentry **out);
mstatus catload(const srcentry *source, strview id, stopflag *cancel, results **out, const char **why);
extern const char *yttoken;
bool ytclients(strview list);
[[nodiscard]] const char *ytlogin(void);
[[nodiscard]] jdoc *ytplayer(src *s, strview id);
uz ytoptions(jval *root, trackopt options[32]);
