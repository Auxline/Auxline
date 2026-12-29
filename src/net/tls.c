// SPDX-License-Identifier: Apache-2.0
#include "crypto.h"
#include "net/net.h"
bool use6;
typedef struct tls {
 aead in;
 u8 ivin[12], secretin[32], secretout[32];
 u64 seqin, seqout;
 u8 *raw, *cipher, head[22];
 uz rlen, plen, ppos, clen, cpos, pend, hlen, body, from;
 bool eof;
} tls;
webstream *socknew(int fd) {
 webstream *s= malloc(sizeof(*s));
 setsockopt(fd, prototcp, nodelay, &(int){1}, sizeof(int));
 *s= (webstream){.fd= fd};
 return s;
}
void sockfree(webstream *s) {
 if(!s) return;
 if(s->tls) {
  free(s->tls->raw);
  free(s->tls->cipher);
  free(s->tls);
 }
 close(s->fd);
 free(s);
}
static bool await(int fd, short events, i64 until) {
 i64 left;
 while((left= until - monoms()) > 0)
  if(poll(&(struct pollfd){.fd= fd, .events= events}, 1, (int)left) > 0) return true;
 return false;
}
static bool sendall(webstream *s, const u8 *data, uz n, i64 until) {
 while(n) {
  const iz sent= send(s->fd, data, n, 0);
  if(sent > 0) data+= sent, n-= (uz)sent;
  else if(errno != EAGAIN || !await(s->fd, POLLOUT, until)) return false;
 }
 return true;
}
static void expand(const u8 *secret, const char *label, const u8 *ctx, uz ctxlen, u8 *out, uz n) {
 u8 info[96];
 const uz labellen= strlen(label) + 6;
 info[0]= (u8)(n >> 8), info[1]= (u8)n, info[2]= (u8)labellen;
 memcpy(info + 3, "tls13 ", 6), memcpy(info + 9, label, labellen - 6);
 info[3 + labellen]= (u8)ctxlen;
 memcpy(info + 4 + labellen, ctx, ctxlen);
 hkdf(out, n, secret, info, 4 + labellen + ctxlen);
}
static void derive(const u8 *secret, const char *label, const u8 *hash, u8 *out) { expand(secret, label, hash, 32, out, 32); }
static void keys(const u8 *secret, aead *a, u8 *iv) {
 u8 key[16];
 expand(secret, "key", nullptr, 0, key, 16);
 expand(secret, "iv", nullptr, 0, iv, 12);
 aeadinit(a, key, 16, 16);
}
static void rekey(tls *t) {
 keys(t->secretin, &t->in, t->ivin);
 t->seqin= 0;
}
static void nonce(const u8 *iv, u64 seq, u8 *out) {
 memcpy(out, iv, 12);
 seq= bswap(seq);
 for(int i= 0; i < 8; ++i) out[4 + i]^= ((u8 *)&seq)[i];
}
static void seal(tls *t, const u8 *data, uz n, u8 type) {
 if(!t->cipher) t->cipher= malloc(16411);
 u8 *p= t->cipher, iv[12], no[12];
 aead out;
 keys(t->secretout, &out, iv);
 p[0]= 23, p[1]= 3, p[2]= 3;
 writebe16(p + 3, (u16)(n + 17));
 memcpy(p + 5, data, n);
 p[5 + n]= type;
 nonce(iv, t->seqout++, no);
 t->clen= 5 + aeadseal(&out, p + 5, no, p + 5, n + 1, p, 5), t->cpos= 0;
}
static uz whole(const tls *t) { return 5 + (uz)readbe16(t->raw + 3); }
static u8 reveal(tls *t, uz *n) {
 u8 no[12], *p= t->raw + 5;
 nonce(t->ivin, t->seqin++, no);
 *n= aeadopen(&t->in, p, no, p, whole(t) - 5);
 while(!p[--*n]) {}
 return p[*n];
}
static void consume(tls *t) {
 const uz n= whole(t);
 t->rlen-= n;
 memmove(t->raw, t->raw + n, t->rlen);
}
static bool record(webstream *s, i64 until) {
 tls *t= s->tls;
 for(;;) {
  if(t->rlen >= 5 && t->rlen >= whole(t)) {
   if(t->raw[0] != 20) return true;
   consume(t);
   continue;
  }
  if(!await(s->fd, POLLIN, until)) return false;
  const iz got= recv(s->fd, t->raw + t->rlen, 16645 - t->rlen, 0);
  if(got <= 0) return false;
  t->rlen+= (uz)got;
 }
}
static u8 *ext(u8 *p, u16 type, const u8 *data, uz n) {
 writebe16(p, type);
 writebe16(p + 2, (u16)n);
 memcpy(p + 4, data, n);
 return p + 4 + n;
}
static uz hello(u8 *buf, const char *host, const u8 *random, const u8 *pub) {
 u8 *p= buf + 9;
 *p++= 3, *p++= 3;
 memcpy(p, random, 32), p+= 32;
 *p++= 32;
 memcpy(p, random, 32), p+= 32;
 *p++= 0, *p++= 2, *p++= 0x13, *p++= 1;
 *p++= 1, *p++= 0;
 u8 *extlen= p;
 p+= 2;
 if(!strchr(host, ':') && (host[0] < '0' || host[0] > '9')) {
  const uz n= strlen(host);
  u8 data[262];
  writebe16(data, (u16)(n + 3));
  data[2]= 0;
  writebe16(data + 3, (u16)n);
  memcpy(data + 5, host, n);
  p= ext(p, 0, data, n + 5);
 }
 p= ext(p, 10, (const u8 *)"\0\2\0\x17", 4);
 p= ext(p, 13, (const u8 *)"\0\x10\x4\x3\x8\x4\x4\x1\x5\x3\x8\x5\x5\x1\x8\x6\x6\x1", 18);
 p= ext(p, 16, (const u8 *)"\0\x9\x8http/1.1", 11);
 p= ext(p, 43, (const u8 *)"\2\x3\x4", 3);
 p= ext(p, 45, (const u8 *)"\1\1", 2);
 u8 share[71]= {0, 69, 0, 0x17, 0, 65};
 memcpy(share + 6, pub, 65);
 p= ext(p, 51, share, 71);
 writebe16(extlen, (u16)(p - extlen - 2));
 buf[0]= 22, buf[1]= 3, buf[2]= 1;
 writebe16(buf + 3, (u16)(p - buf - 5));
 buf[5]= 1;
 buf[6]= 0;
 writebe16(buf + 7, (u16)(p - buf - 9));
 return (uz)(p - buf);
}
static const u8 *servhello(const u8 *p) {
 p+= 38;
 p+= 4 + *p;
 for(const u8 *end= p + 2 + readbe16(p), *at= p + 2; at < end; at+= 4 + readbe16(at + 2))
  if(readbe16(at) == 51 && readbe16(at + 2) == 69) return at + 8;
 return nullptr;
}
static bool handshake(webstream *s, const char *host, i64 until) {
 tls *t= s->tls= calloc(1, sizeof(*t));
 t->raw= malloc(16645);
 t->hlen= 17;
 u8 random[32], buf[1024];
 p256key key;
 p256new(&key);
 getrandom(random, 32, 0);
 const uz n= hello(buf, host, random, key.pub);
 if(!sendall(s, buf, n, until) || !record(s, until) || t->raw[0] != 22) return false;
 const u8 *peer= servhello(t->raw + 5);
 if(!peer) return false;
 u8 shared[32], early[32], derived[32], secret[32], hash[32], emptyhash[32];
 p256dh(shared, key.priv, peer);
 shactx transcript;
 shainit(&transcript);
 shaadd(&transcript, buf + 5, n - 5);
 shaadd(&transcript, t->raw + 5, whole(t) - 5);
 consume(t);
 hmac256(early, (const u8[32]){}, (const u8[32]){}, 32);
 sha256(emptyhash, "", 0);
 derive(early, "derived", emptyhash, derived);
 hmac256(secret, derived, shared, 32);
 shactx copy= transcript;
 shaend(&copy, hash);
 derive(secret, "c hs traffic", hash, t->secretout);
 derive(secret, "s hs traffic", hash, t->secretin);
 rekey(t);
 uz left= 0;
 u8 head[4];
 bool done= false;
 while(!done) {
  uz pn;
  if(!record(s, until) || t->raw[0] != 23 || reveal(t, &pn) != 22) return false;
  const u8 *p= t->raw + 5;
  while(pn) {
   if(left < 4) {
    const uz take= pn < 4 - left ? pn : 4 - left;
    memcpy(head + left, p, take);
    shaadd(&transcript, p, take);
    left+= take, p+= take, pn-= take;
    if(left < 4) break;
    left= 4 + ((uz)head[1] << 16 | (uz)head[2] << 8 | head[3]);
   }
   const uz take= pn < left - 4 ? pn : left - 4;
   shaadd(&transcript, p, take);
   p+= take, pn-= take, left-= take;
   if(left == 4) {
    done= head[0] == 20;
    left= 0;
   }
  }
  consume(t);
 }
 copy= transcript;
 shaend(&copy, hash);
 u8 master[32], appin[32], appout[32], finkey[32], finished[36]= {20, 0, 0, 32};
 derive(secret, "derived", emptyhash, derived);
 hmac256(master, derived, (const u8[32]){}, 32);
 derive(master, "c ap traffic", hash, appout);
 derive(master, "s ap traffic", hash, appin);
 expand(t->secretout, "finished", nullptr, 0, finkey, 32);
 hmac256(finished + 4, finkey, hash, 32);
 seal(t, finished, 36, 22);
 if(!sendall(s, t->cipher, t->clen, until)) return false;
 t->clen= 0;
 memcpy(t->secretin, appin, 32);
 memcpy(t->secretout, appout, 32);
 rekey(t);
 t->seqout= 0;
 return true;
}
static bool leave(int fd, u64 net) {
 struct sock6 from= {.family= af6};
 net= bswap(net);
 memcpy(&from.addr, &net, 8);
 memcpy(from.addr.v + 8, &net, 8);
 return !setsockopt(fd, proto6, freebind, &(int){1}, sizeof(int)) && !bind(fd, (struct sockaddr *)&from, sizeof(from));
}
static webstream *join(const struct addrinfo *a, const weburl *url, i64 until) {
 webstream *s= socknew(socket(a->family, sockstream | socknb | sockexec, 0));
 int error= url->net && !leave(s->fd, url->net);
 if(!error && connect(s->fd, a->addr, a->len)) {
  error= errno;
  if(error == EINPROGRESS && await(s->fd, POLLOUT, until)) getsockopt(s->fd, solsock, soerror, &error, &(slen){sizeof(error)});
 }
 if(!error && (!url->tls || handshake(s, url->host, until))) return s;
 sockfree(s);
 return nullptr;
}
webstream *sockdial(const weburl *url, i64 until) {
 struct addrinfo *list= lookup(url->host, url->port, use6 ? afany : af4, until);
 int kind= af4;
 for(const struct addrinfo *a= list; a; a= a->next) kind= a->family == af6 ? af6 : kind;
 webstream *s= nullptr;
 for(const struct addrinfo *a= list; a && !s; a= a->next) s= a->family == kind ? join(a, url, until) : nullptr;
 addrfree(list);
 return s;
}
int listenon(const char *host, unsigned port) {
 struct addrinfo *a= lookup(host, port, afany, i64max);
 if(!a) return -1;
 const int fd= socket(a->family, sockstream | socknb | sockexec, 0);
 setsockopt(fd, solsock, reuseaddr, &(int){1}, sizeof(int));
 const bool up= !bind(fd, a->addr, a->len) && !listen(fd, SOMAXCONN);
 addrfree(a);
 if(up) return fd;
 close(fd);
 return -1;
}
static bool flush(webstream *s) {
 tls *t= s->tls;
 while(t->cpos < t->clen) {
  const iz sent= send(s->fd, t->cipher + t->cpos, t->clen - t->cpos, 0);
  if(sent <= 0) return false;
  t->cpos+= (uz)sent;
 }
 free(t->cipher);
 t->cipher= nullptr;
 t->clen= t->cpos= 0;
 return true;
}
static void update(tls *t, bool in) {
 u8 next[32];
 expand(in ? t->secretin : t->secretout, "traffic upd", nullptr, 0, next, 32);
 memcpy(in ? t->secretin : t->secretout, next, 32);
 if(in) rekey(t);
 else t->seqout= 0;
}
static void drop(tls *t) {
 consume(t);
 if(t->rlen) return;
 free(t->raw);
 t->raw= nullptr;
}
static webrc pull(webstream *s, void *out, uz cap, uz *n) {
 const iz got= recv(s->fd, out, cap, 0);
 *n= got > 0 ? (uz)got : 0;
 return got > 0 ? wcok : !got ? wceof : errno == EAGAIN ? wcreading : wcbroken;
}
webrc sockread(webstream *s, void *out, uz cap, uz *n) {
 tls *t= s->tls;
 if(!t) return pull(s, out, cap, n);
 while(!t->eof) {
  webrc r;
  uz got;
  if(t->ppos < t->plen) {
   *n= cap < t->plen - t->ppos ? cap : t->plen - t->ppos;
   memcpy(out, t->raw + t->ppos, *n);
   t->ppos+= *n;
   if(t->ppos == t->plen) drop(t);
   return wcok;
  }
  if(t->body) {
   u8 no[12];
   r= pull(s, out, cap < t->body ? cap : t->body, n);
   nonce(t->ivin, t->seqin, no);
   aeadpart(&t->in, no, out, *n, t->from);
   t->from+= *n;
   t->body-= *n;
   t->seqin+= !t->body;
   return r;
  }
  if(!t->raw) {
   r= pull(s, t->head + t->hlen, sizeof(t->head) - t->hlen, &got);
   if(r != wcok) return r;
   t->hlen+= got;
   if(t->hlen < sizeof(t->head)) continue;
   const uz size= readbe16(t->head + 20);
   t->hlen= t->from= 0;
   if(size > 4096) {
    t->body= size - 17;
    continue;
   }
   t->hlen= 17;
   t->rlen= 5;
   t->raw= memcpy(malloc(size + 5), t->head + 17, 5);
  }
  const uz need= t->rlen < 5 ? 5 : whole(t);
  if(t->rlen < need) {
   r= pull(s, t->raw + t->rlen, need - t->rlen, &got);
   if(r != wcok) return r;
   t->rlen+= got;
   continue;
  }
  if(t->raw[0] != 23) return wcbroken;
  uz pn;
  const u8 inner= reveal(t, &pn);
  if(inner == 21) break;
  if(inner == 23 && pn) {
   t->ppos= 5, t->plen= 5 + pn;
   continue;
  }
  const bool renew= inner == 22 && t->raw[5] == 24, asked= t->raw[9] == 1;
  drop(t);
  if(!renew) continue;
  update(t, true);
  if(asked && !t->clen) {
   seal(t, (const u8[]){24, 0, 0, 1, 0}, 5, 22);
   t->pend= 0;
   flush(s);
   update(t, false);
  }
 }
 t->eof= true;
 return wceof;
}
webrc sockwrite(webstream *s, const void *data, uz size, uz *n) {
 tls *t= s->tls;
 if(!t) {
  const iz sent= send(s->fd, data, size, 0);
  if(sent > 0) {
   *n= (uz)sent;
   return wcok;
  }
  return errno == EAGAIN ? wcwriting : wcbroken;
 }
 if(t->clen && !flush(s)) return errno == EAGAIN ? wcwriting : wcbroken;
 if(!t->pend) {
  t->pend= size < 16384 ? size : 16384;
  seal(t, data, t->pend, 23);
  if(!flush(s)) return errno == EAGAIN ? wcwriting : wcbroken;
 }
 *n= t->pend;
 t->pend= 0;
 return wcok;
}
