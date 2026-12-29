// SPDX-License-Identifier: Apache-2.0
#pragma once
typedef enum : int { wcok, wcheaders, wcbody, wcdone, wcmessage, wcpong, wcclose, wcreading, wcwriting, wceof, wcbroken, wctimeout } webrc;
typedef struct weburl {
 u64 net;
 u16 port;
 bool tls;
 char host[254], target[8193];
} weburl;
bool urlparse(strview text, weburl *u);
bool urlhop(weburl *u, strview to);
weburl *urlnew(strview text);
[[nodiscard]] weburl *urlkeep(weburl *old, const weburl *u);
void urlcopy(weburl *u, const weburl *kept);
typedef struct webstream {
 int fd;
 struct tls *tls;
} webstream;
extern bool use6;
[[nodiscard]] webstream *socknew(int fd);
[[nodiscard]] webstream *sockdial(const weburl *url, i64 until);
void sockfree(webstream *s);
webrc sockread(webstream *s, void *out, uz cap, uz *n);
webrc sockwrite(webstream *s, const void *data, uz size, uz *n);
int listenon(const char *host, unsigned port);
typedef struct webhead {
 strview method, target, fields;
 u64 length;
 unsigned status;
 bool chunked;
} webhead;
strview httpfind(const webhead *h, const char *name);
bool httphas(const webhead *h, const char *name, const char *token);
typedef struct webconn {
 struct webconn *next;
 webstream *stream;
 u8 *buf;
 uz cap, pos, len, start;
 u64 left;
 int state;
 bool server, keep, ahead, line, ext;
 webhead head;
 i64 parked;
 u64 net;
 u16 port;
 bool tls;
 char host[254];
} webconn;
typedef struct webreq {
 const weburl *url;
 const char *method, *fields;
 const strview *lines;
 uz count;
 strview body;
} webreq;
[[nodiscard]] webconn *httpopen(webstream *s, bool server);
void httpfree(webconn *c);
void httpnext(webconn *c);
webrc httpread(webconn *c, strview *body);
typedef struct webdial webdial;
[[nodiscard]] webdial *dialstart(const weburl *url, i64 until, bool ws);
int dialfd(const webdial *d);
[[nodiscard]] webconn *dialtake(webdial *d);
typedef struct webcheck {
 bool (*stop)(const void *ctx);
 const void *ctx;
} webcheck;
extern thread_local void (*onwait)(bool);
void waiting(bool on);
webrc webask(webconn **conn, const webreq *q, const webcheck *check, i64 dialby, i64 until);
webrc webstep(webconn *c, const webcheck *check, i64 until, strview *body);
typedef struct httpreply {
 u8 *data;
 uz size, cap;
} httpreply;
static inline strview replytext(const httpreply *r) { return (strview){(const char *)r->data, r->size}; }
void replyroom(httpreply *r, uz more);
void replyadd(httpreply *r, strview data);
void replyfree(httpreply *r);
typedef struct codes {
 u32 limit[16];
 int first[16];
 u16 sorted[288];
} codes;
typedef struct zip {
 u64 bits;
 unsigned n, stage, left, at;
 u16 nwords, total;
 u8 last, size[320];
 codes words, offsets;
 u32 fastwords[1024], fastoff[256];
} zip;
void unzip(zip *z, strview part, httpreply *r);
webrc webbody(webconn *c, const webcheck *check, httpreply **out);
void webpark(webconn **conn);
void webclean(void);
typedef struct wslink {
 webstream *stream;
 u8 *in, *out;
 uz incap, pos, len, msg, outcap, head, tail;
 u8 opcode;
 bool client, closing;
} wslink;
[[nodiscard]] wslink *wsopen(webconn *c);
void wsfree(wslink *l);
void wsput(wslink *l, u8 opcode, const void *data, uz n);
webrc wsflush(wslink *l);
webrc wsread(wslink *l, u8 *opcode, strview *data);
