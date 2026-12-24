// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "clock.h"
#include "text.h"
typedef enum : int { wcok, wcheaders, wcbody, wcdone, wcmessage, wcpong, wcclose, wcreading, wcwriting, wceof, wcinvalid, wcnomem, wcbroken, wctimeout } webrc;
typedef struct weburl {
 uint64_t net;
 uint16_t port;
 bool tls;
 char host[254], target[8193];
} weburl;
bool urlparse(strview text, weburl *u);
bool urlredirect(weburl *u, strview to);
weburl *urlnew(strview text);
[[nodiscard]] weburl *urlkeep(weburl *old, const weburl *u);
void urlcopy(weburl *u, const weburl *kept);
typedef struct webstream {
 int fd;
 struct ssl_st *ssl;
} webstream;
extern bool just4;
bool tlsinit(void);
[[nodiscard]] webstream *streamnew(int fd);
[[nodiscard]] webstream *streamdial(const weburl *url, int64_t until);
void streamfree(webstream *s);
webrc streamread(webstream *s, void *out, size_t cap, size_t *n);
webrc streamwrite(webstream *s, const void *data, size_t size, size_t *n);
int listenon(const char *host, unsigned port);
typedef struct webhead {
 strview method, target, fields;
 uint64_t length;
 unsigned status;
 bool sized, chunked, icy;
} webhead;
strview httpfind(const webhead *h, const char *name);
bool httphas(const webhead *h, const char *name, const char *token);
typedef struct webconn {
 struct webconn *next;
 webstream *stream;
 uint8_t *buf;
 size_t cap, pos, len, start;
 uint64_t left;
 int state;
 bool server, keep, line, ext;
 webhead head;
 int64_t parked;
 uint64_t net;
 uint16_t port;
 bool tls;
 char host[254];
} webconn;
typedef struct webreq {
 const weburl *url;
 const char *method, *fields;
 const strview *lines;
 size_t count;
 strview body;
} webreq;
[[nodiscard]] webconn *httpopen(webstream *s, bool server);
void httpfree(webconn *c);
void httpnext(webconn *c);
webrc httpread(webconn *c, strview *body);
typedef struct webdial webdial;
[[nodiscard]] webdial *dialstart(const weburl *url, int64_t until, bool ws);
int dialfd(const webdial *d);
[[nodiscard]] webconn *dialtake(webdial *d);
typedef struct webcheck {
 bool (*stop)(const void *ctx);
 const void *ctx;
} webcheck;
webrc webask(webconn **conn, const webreq *q, const webcheck *check, int64_t dialby, int64_t until);
webrc webstep(webconn *c, const webcheck *check, int64_t until, strview *body);
typedef struct httpreply {
 uint8_t *data;
 size_t size, cap;
} httpreply;
static inline strview replytext(const httpreply *r) { return (strview){(const char *)r->data, r->size}; }
bool replyroom(httpreply *r, size_t more);
bool replyadd(httpreply *r, strview data);
void replyfree(httpreply *r);
typedef struct codes {
 uint32_t limit[16];
 int first[16];
 uint16_t sorted[288];
} codes;
typedef struct zip {
 uint64_t bits;
 unsigned n, stage, left, at;
 uint16_t nwords, total;
 uint8_t flags, last, size[320];
 codes words, offsets;
 uint32_t fastwords[1024], fastoffsets[256];
} zip;
webrc unzip(zip *z, strview part, httpreply *r);
webrc webbody(webconn *c, const webcheck *check, httpreply **out);
void webpark(webconn **conn);
void webclean(void);
typedef struct wslink {
 webstream *stream;
 uint8_t *in, *out;
 size_t incap, pos, len, msg, outcap, head, tail;
 uint8_t opcode;
 bool client, closing;
} wslink;
[[nodiscard]] wslink *wsopen(webconn *c);
void wsfree(wslink *l);
bool wsput(wslink *l, uint8_t opcode, const void *data, size_t n);
webrc wsflush(wslink *l);
webrc wsread(wslink *l, uint8_t *opcode, strview *data);
