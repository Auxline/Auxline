// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "crypto.h"
#include "webcurl.h"
#include <endian.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <unistd.h>
bool just4;
typedef struct tls {
 aead in, out;
 uint8_t ivin[12], ivout[12], secretin[32], secretout[32];
 uint64_t seqin, seqout;
 uint8_t *raw, *cipher;
 size_t rlen, plen, ppos, clen, cpos, pend;
 bool eof;
} tls;
webstream *streamnew(int fd) {
 if(fd < 0) return nullptr;
 webstream *s = malloc(sizeof(*s));
 setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &(int){1}, sizeof(int));
 *s = (webstream){.fd = fd};
 return s;
}
void streamfree(webstream *s) {
 if(!s) return;
 if(s->tls) {
  free(s->tls->raw);
  free(s->tls->cipher);
  free(s->tls);
 }
 close(s->fd);
 free(s);
}
static bool await(int fd, short events, int64_t until) {
 int64_t left;
 while((left = until - mono_ms()) > 0)
  if(poll(&(struct pollfd){.fd = fd, .events = events}, 1, (int)left) > 0) return true;
 return false;
}
static bool sendall(webstream *s, const uint8_t *data, size_t n, int64_t until) {
 while(n) {
  const ssize_t sent = send(s->fd, data, n, 0);
  if(sent > 0) data += sent, n -= (size_t)sent;
  else if(errno != EAGAIN || !await(s->fd, POLLOUT, until)) return false;
 }
 return true;
}
static void expand(const uint8_t *secret, const char *label, const uint8_t *ctx, size_t ctxlen, uint8_t *out, size_t n) {
 uint8_t info[96];
 const size_t labellen = strlen(label) + 6;
 info[0] = (uint8_t)(n >> 8), info[1] = (uint8_t)n, info[2] = (uint8_t)labellen;
 memcpy(info + 3, "tls13 ", 6);
 memcpy(info + 9, label, labellen - 6);
 info[3 + labellen] = (uint8_t)ctxlen;
 memcpy(info + 4 + labellen, ctx, ctxlen);
 hkdf(out, n, secret, info, 4 + labellen + ctxlen);
}
static void derive(const uint8_t *secret, const char *label, const uint8_t *hash, uint8_t *out) { expand(secret, label, hash, 32, out, 32); }
static void rekey(tls *t, bool in) {
 uint8_t key[16];
 expand(in ? t->secretin : t->secretout, "key", nullptr, 0, key, 16);
 expand(in ? t->secretin : t->secretout, "iv", nullptr, 0, in ? t->ivin : t->ivout, 12);
 aeadinit(in ? &t->in : &t->out, aesgcm, key, 16);
 if(in) t->seqin = 0;
 else t->seqout = 0;
}
static void nonce(const uint8_t *iv, uint64_t seq, uint8_t *out) {
 memcpy(out, iv, 12);
 for(int i = 0; i < 8; ++i) out[11 - i] ^= (uint8_t)(seq >> i * 8);
}
static void seal(tls *t, const uint8_t *data, size_t n, uint8_t type) {
 if(!t->cipher) t->cipher = malloc(16411);
 uint8_t *p = t->cipher, no[12];
 p[0] = 23, p[1] = 3, p[2] = 3;
 writebe16(p + 3, (uint16_t)(n + 17));
 memcpy(p + 5, data, n);
 p[5 + n] = type;
 nonce(t->ivout, t->seqout++, no);
 t->clen = 5 + aeadseal(&t->out, p + 5, no, p + 5, n + 1, p, 5), t->cpos = 0;
}
static size_t whole(const tls *t) { return 5 + (size_t)readbe16(t->raw + 3); }
static uint8_t open(tls *t, size_t *n) {
 uint8_t no[12], *p = t->raw + 5;
 nonce(t->ivin, t->seqin++, no);
 *n = aeadopen(&t->in, p, no, p, whole(t) - 5);
 while(!p[--*n]) {}
 return p[*n];
}
static void consume(tls *t) {
 const size_t n = whole(t);
 t->rlen -= n;
 memmove(t->raw, t->raw + n, t->rlen);
}
static bool record(webstream *s, int64_t until) {
 tls *t = s->tls;
 for(;;) {
  if(t->rlen >= 5 && t->rlen >= whole(t)) {
   if(t->raw[0] != 20) return true;
   consume(t);
   continue;
  }
  if(!await(s->fd, POLLIN, until)) return false;
  const ssize_t got = recv(s->fd, t->raw + t->rlen, 16645 - t->rlen, 0);
  if(got <= 0) return false;
  t->rlen += (size_t)got;
 }
}
static uint8_t *ext(uint8_t *p, uint16_t type, const uint8_t *data, size_t n) {
 writebe16(p, type);
 writebe16(p + 2, (uint16_t)n);
 memcpy(p + 4, data, n);
 return p + 4 + n;
}
static size_t hello(uint8_t *buf, const char *host, const uint8_t *random, const uint8_t *pub) {
 uint8_t *p = buf + 9;
 *p++ = 3, *p++ = 3;
 memcpy(p, random, 32), p += 32;
 *p++ = 32;
 memcpy(p, random, 32), p += 32;
 *p++ = 0, *p++ = 2, *p++ = 0x13, *p++ = 1;
 *p++ = 1, *p++ = 0;
 uint8_t *extlen = p;
 p += 2;
 if(!strchr(host, ':') && (host[0] < '0' || host[0] > '9')) {
  const size_t n = strlen(host);
  uint8_t data[262];
  writebe16(data, (uint16_t)(n + 3));
  data[2] = 0;
  writebe16(data + 3, (uint16_t)n);
  memcpy(data + 5, host, n);
  p = ext(p, 0, data, n + 5);
 }
 p = ext(p, 10, (const uint8_t *)"\0\2\0\x17", 4);
 p = ext(p, 13, (const uint8_t *)"\0\x10\x4\x3\x8\x4\x4\x1\x5\x3\x8\x5\x5\x1\x8\x6\x6\x1", 18);
 p = ext(p, 16, (const uint8_t *)"\0\x9\x8http/1.1", 11);
 p = ext(p, 43, (const uint8_t *)"\2\x3\x4", 3);
 p = ext(p, 45, (const uint8_t *)"\1\1", 2);
 uint8_t share[71] = {0, 69, 0, 0x17, 0, 65};
 memcpy(share + 6, pub, 65);
 p = ext(p, 51, share, 71);
 writebe16(extlen, (uint16_t)(p - extlen - 2));
 buf[0] = 22, buf[1] = 3, buf[2] = 1;
 writebe16(buf + 3, (uint16_t)(p - buf - 5));
 buf[5] = 1;
 buf[6] = 0;
 writebe16(buf + 7, (uint16_t)(p - buf - 9));
 return (size_t)(p - buf);
}
static const uint8_t *serverhello(const uint8_t *p) {
 p += 38;
 p += 4 + *p;
 for(const uint8_t *end = p + 2 + readbe16(p), *at = p + 2; at < end; at += 4 + readbe16(at + 2))
  if(readbe16(at) == 51 && readbe16(at + 2) == 69) return at + 8;
 return nullptr;
}
static bool handshake(webstream *s, const char *host, int64_t until) {
 tls *t = s->tls = calloc(1, sizeof(*t));
 t->raw = malloc(16645);
 uint8_t random[32], buf[1024];
 p256key key;
 p256new(&key);
 randbytes(random, 32);
 const size_t n = hello(buf, host, random, key.pub);
 if(!sendall(s, buf, n, until) || !record(s, until) || t->raw[0] != 22) return false;
 const uint8_t *peer = serverhello(t->raw + 5);
 if(!peer) return false;
 uint8_t shared[32], early[32], derived[32], secret[32], hash[32], emptyhash[32];
 p256dh(shared, key.priv, peer);
 sha256ctx transcript;
 sha256init(&transcript);
 sha256add(&transcript, buf + 5, n - 5);
 sha256add(&transcript, t->raw + 5, whole(t) - 5);
 consume(t);
 hmac256(early, (const uint8_t[32]){}, (const uint8_t[32]){}, 32);
 sha256(emptyhash, "", 0);
 derive(early, "derived", emptyhash, derived);
 hmac256(secret, derived, shared, 32);
 sha256ctx copy = transcript;
 sha256end(&copy, hash);
 derive(secret, "c hs traffic", hash, t->secretout);
 derive(secret, "s hs traffic", hash, t->secretin);
 rekey(t, true);
 rekey(t, false);
 size_t left = 0;
 uint8_t head[4];
 bool done = false;
 while(!done) {
  size_t pn;
  if(!record(s, until) || t->raw[0] != 23 || open(t, &pn) != 22) return false;
  const uint8_t *p = t->raw + 5;
  while(pn) {
   if(left < 4) {
    const size_t take = pn < 4 - left ? pn : 4 - left;
    memcpy(head + left, p, take);
    sha256add(&transcript, p, take);
    left += take, p += take, pn -= take;
    if(left < 4) break;
    left = 4 + ((size_t)head[1] << 16 | (size_t)head[2] << 8 | head[3]);
   }
   const size_t take = pn < left - 4 ? pn : left - 4;
   sha256add(&transcript, p, take);
   p += take, pn -= take, left -= take;
   if(left == 4) {
    done = head[0] == 20;
    left = 0;
   }
  }
  consume(t);
 }
 copy = transcript;
 sha256end(&copy, hash);
 uint8_t master[32], appin[32], appout[32], finkey[32], finished[36] = {20, 0, 0, 32};
 derive(secret, "derived", emptyhash, derived);
 hmac256(master, derived, (const uint8_t[32]){}, 32);
 derive(master, "c ap traffic", hash, appout);
 derive(master, "s ap traffic", hash, appin);
 expand(t->secretout, "finished", nullptr, 0, finkey, 32);
 hmac256(finished + 4, finkey, hash, 32);
 seal(t, finished, 36, 22);
 if(!sendall(s, t->cipher, t->clen, until)) return false;
 t->clen = 0;
 memcpy(t->secretin, appin, 32);
 memcpy(t->secretout, appout, 32);
 rekey(t, true);
 rekey(t, false);
 return true;
}
static bool leave(int fd, uint64_t net) {
 struct sockaddr_in6 from = {.sin6_family = AF_INET6};
 net = htobe64(net);
 memcpy(&from.sin6_addr, &net, 8);
 memcpy(from.sin6_addr.s6_addr + 8, &net, 8);
 return !setsockopt(fd, IPPROTO_IPV6, IPV6_FREEBIND, &(int){1}, sizeof(int)) && !bind(fd, (struct sockaddr *)&from, sizeof(from));
}
static webstream *join(const struct addrinfo *a, const weburl *url, int64_t until) {
 webstream *s = streamnew(socket(a->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
 if(!s) return nullptr;
 int error = url->net && !leave(s->fd, url->net);
 if(!error && connect(s->fd, a->ai_addr, a->ai_addrlen)) {
  error = errno;
  if(error == EINPROGRESS && await(s->fd, POLLOUT, until)) getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &error, &(socklen_t){sizeof(error)});
 }
 if(!error && (!url->tls || handshake(s, url->host, until))) return s;
 streamfree(s);
 return nullptr;
}
static struct addrinfo *lookup(const char *host, unsigned port, int family) {
 char service[6];
 snprintf(service, sizeof(service), "%u", port);
 struct addrinfo *list;
 return getaddrinfo(host, service, &(const struct addrinfo){.ai_flags = AI_NUMERICSERV, .ai_family = family, .ai_socktype = SOCK_STREAM}, &list) ? nullptr : list;
}
webstream *streamdial(const weburl *url, int64_t until) {
 struct addrinfo *list = lookup(url->host, url->port, url->net ? AF_INET6 : just4 ? AF_INET : AF_UNSPEC);
 webstream *s = nullptr;
 for(const struct addrinfo *a = list; a && !s; a = a->ai_next) s = join(a, url, until);
 if(list) freeaddrinfo(list);
 return s;
}
int listenon(const char *host, unsigned port) {
 struct addrinfo *a = lookup(host, port, AF_UNSPEC);
 if(!a) return -1;
 const int fd = socket(a->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
 setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int));
 const bool up = !bind(fd, a->ai_addr, a->ai_addrlen) && !listen(fd, SOMAXCONN);
 freeaddrinfo(a);
 if(up) return fd;
 close(fd);
 return -1;
}
static bool flush(webstream *s) {
 tls *t = s->tls;
 while(t->cpos < t->clen) {
  const ssize_t sent = send(s->fd, t->cipher + t->cpos, t->clen - t->cpos, 0);
  if(sent <= 0) return false;
  t->cpos += (size_t)sent;
 }
 free(t->cipher);
 t->cipher = nullptr;
 t->clen = t->cpos = 0;
 return true;
}
static void update(tls *t, bool in) {
 uint8_t next[32];
 expand(in ? t->secretin : t->secretout, "traffic upd", nullptr, 0, next, 32);
 memcpy(in ? t->secretin : t->secretout, next, 32);
 rekey(t, in);
}
webrc streamread(webstream *s, void *out, size_t cap, size_t *n) {
 tls *t = s->tls;
 if(!t) {
  const ssize_t got = recv(s->fd, out, cap, 0);
  if(got > 0) {
   *n = (size_t)got;
   return wcok;
  }
  return !got ? wceof : errno == EAGAIN ? wcreading : wcbroken;
 }
 if(t->eof) return wceof;
 for(;;) {
  if(t->ppos < t->plen) {
   *n = cap < t->plen - t->ppos ? cap : t->plen - t->ppos;
   memcpy(out, t->raw + t->ppos, *n);
   t->ppos += *n;
   if(t->ppos == t->plen) {
    consume(t);
    if(!t->rlen) free(t->raw), t->raw = nullptr;
   }
   return wcok;
  }
  if(t->rlen < 5 || t->rlen < whole(t)) {
   if(!t->raw) t->raw = malloc(16645);
   const ssize_t got = recv(s->fd, t->raw + t->rlen, 16645 - t->rlen, 0);
   if(got > 0) t->rlen += (size_t)got;
   else if(!got) return t->eof = true, wceof;
   else if(errno != EAGAIN) return wcbroken;
   else {
    if(!t->rlen) free(t->raw), t->raw = nullptr;
    return wcreading;
   }
   continue;
  }
  if(t->raw[0] != 23) return wcbroken;
  size_t pn;
  const uint8_t inner = open(t, &pn);
  if(inner == 21) return t->eof = true, wceof;
  if(inner == 23 && pn) {
   t->ppos = 5, t->plen = 5 + pn;
   continue;
  }
  const bool renew = inner == 22 && t->raw[5] == 24, asked = t->raw[9] == 1;
  consume(t);
  if(!renew) continue;
  update(t, true);
  if(asked && !t->clen) {
   seal(t, (const uint8_t[]){24, 0, 0, 1, 0}, 5, 22);
   t->pend = 0;
   flush(s);
   update(t, false);
  }
 }
}
webrc streamwrite(webstream *s, const void *data, size_t size, size_t *n) {
 tls *t = s->tls;
 if(!t) {
  const ssize_t sent = send(s->fd, data, size, 0);
  if(sent > 0) {
   *n = (size_t)sent;
   return wcok;
  }
  return errno == EAGAIN ? wcwriting : wcbroken;
 }
 if(t->clen) {
  if(!flush(s)) return errno == EAGAIN ? wcwriting : wcbroken;
  if(t->pend) {
   *n = t->pend;
   t->pend = 0;
   return wcok;
  }
 }
 *n = size < 16384 ? size : 16384;
 seal(t, data, *n, 23);
 t->pend = *n;
 if(!flush(s)) return errno == EAGAIN ? wcwriting : wcbroken;
 t->pend = 0;
 return wcok;
}
