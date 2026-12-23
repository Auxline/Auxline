// SPDX-License-Identifier: Apache-2.0
#include "webcurl.h"
#include <endian.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <poll.h>
#include <stdio.h>
#include <unistd.h>
static SSL_CTX *tls;
bool just4;
bool tlsinit(void) {
 tls = SSL_CTX_new(TLS_client_method());
 if(!tls || !SSL_CTX_set_default_verify_paths(tls) || SSL_CTX_set_alpn_protos(tls, (const uint8_t *)"\x08http/1.1", 9)) return false;
 SSL_CTX_set_verify(tls, SSL_VERIFY_PEER, nullptr);
 SSL_CTX_set_mode(tls, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
 return true;
}
webstream *streamnew(int fd) {
 if(fd < 0) return nullptr;
 webstream *s = malloc(sizeof(*s));
 if(!s) {
  close(fd);
  return nullptr;
 }
 setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &(int){1}, sizeof(int));
 *s = (webstream){.fd = fd};
 return s;
}
void streamfree(webstream *s) {
 if(!s) return;
 SSL_free(s->ssl);
 close(s->fd);
 free(s);
}
static bool await(int fd, short events, int64_t until) {
 int64_t left;
 while((left = until - mono_ms()) > 0)
  if(poll(&(struct pollfd){.fd = fd, .events = events}, 1, (int)left) > 0) return true;
 return false;
}
static webrc why(const webstream *s, int code) {
 switch(SSL_get_error(s->ssl, code)) {
 case SSL_ERROR_NONE: return wcok;
 case SSL_ERROR_WANT_READ: return wcreading;
 case SSL_ERROR_WANT_WRITE: return wcwriting;
 case SSL_ERROR_ZERO_RETURN: return wceof;
 default: return wcbroken;
 }
}
static bool handshake(webstream *s, const char *host, int64_t until) {
 s->ssl = SSL_new(tls);
 if(!s->ssl || !SSL_set_fd(s->ssl, s->fd)) return false;
 if(!X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(s->ssl), host) && (!SSL_set_tlsext_host_name(s->ssl, host) || !SSL_set1_host(s->ssl, host))) return false;
 for(;;) {
  const webrc r = why(s, SSL_connect(s->ssl));
  if(r == wcok) return true;
  if((r != wcreading && r != wcwriting) || !await(s->fd, r == wcreading ? POLLIN : POLLOUT, until)) return false;
 }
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
webrc streamread(webstream *s, void *out, size_t cap, size_t *n) {
 const ssize_t got = s->ssl ? SSL_read(s->ssl, out, (int)cap) : recv(s->fd, out, cap, 0);
 if(got > 0) {
  *n = (size_t)got;
  return wcok;
 }
 if(s->ssl) return why(s, (int)got);
 return !got ? wceof : errno == EAGAIN ? wcreading : wcbroken;
}
webrc streamwrite(webstream *s, const void *data, size_t size, size_t *n) {
 const ssize_t sent = s->ssl ? SSL_write(s->ssl, data, (int)size) : send(s->fd, data, size, 0);
 if(sent > 0) {
  *n = (size_t)sent;
  return wcok;
 }
 if(s->ssl) return why(s, (int)sent);
 return errno == EAGAIN ? wcwriting : wcbroken;
}
