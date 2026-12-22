// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include "platform.h"
#include <errno.h>
#include <limits.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
enum phase { connecting, handshake, up, failed };
struct webcurl_stream {
 int fd;
 bool read_eof;
 SSL *ssl;
 enum phase phase;
};
static once_flag socket_bio_once = ONCE_FLAG_INIT;
static BIO_METHOD *socket_bio_method;
static int socket_bio_fd(BIO *bio) { return ((const webcurl_stream *)BIO_get_data(bio))->fd; }
static int socket_bio_read(BIO *bio, char *data, int len) {
 BIO_clear_retry_flags(bio);
 const ssize_t r = socket_read(socket_bio_fd(bio), data, (size_t)len);
 if(r < 0 && would_block()) BIO_set_retry_read(bio);
 return (int)r;
}
static int socket_bio_write(BIO *bio, const char *data, int len) {
 BIO_clear_retry_flags(bio);
 const ssize_t r = socket_write(socket_bio_fd(bio), data, (size_t)len);
 if(r < 0 && would_block()) BIO_set_retry_write(bio);
 return (int)r;
}
static long socket_bio_ctrl(BIO *, int cmd, long, void *) { return cmd == BIO_CTRL_FLUSH; }
static void init_socket_bio(void) {
 int index = BIO_get_new_index();
 if(index < 0) return;
 BIO_METHOD *method = BIO_meth_new(index | BIO_TYPE_SOURCE_SINK | BIO_TYPE_DESCRIPTOR, "webcurl socket");
 if(!method) return;
 if(BIO_meth_set_read(method, socket_bio_read) != 1 || BIO_meth_set_write(method, socket_bio_write) != 1 || BIO_meth_set_ctrl(method, socket_bio_ctrl) != 1) {
  BIO_meth_free(method);
  return;
 }
 socket_bio_method = method;
}
static bool attach_socket_bio(webcurl_stream *s) {
 call_once(&socket_bio_once, init_socket_bio);
 if(!socket_bio_method) return false;
 BIO *bio = BIO_new(socket_bio_method);
 if(!bio) return false;
 BIO_set_data(bio, s);
 BIO_set_init(bio, 1);
 SSL_set_bio(s->ssl, bio, bio);
 return true;
}
static webcurl_result fail(webcurl_stream *s, webcurl_result r) {
 s->phase = failed;
 return r;
}
static webcurl_result ssl_error(webcurl_stream *s, int code) {
 switch(SSL_get_error(s->ssl, code)) {
 case SSL_ERROR_WANT_READ: return wc_want_read;
 case SSL_ERROR_WANT_WRITE: return wc_want_write;
 case SSL_ERROR_ZERO_RETURN: s->read_eof = true; return wc_eof;
 default: return fail(s, wc_tls_error);
 }
}
void stream_free(webcurl_stream *s) {
 if(!s) return;
 SSL_free(s->ssl);
 socket_close(s->fd);
 free(s);
}
int webcurl_stream_fd(const webcurl_stream *s) { return s->fd; }
static once_flag tls_client_once = ONCE_FLAG_INIT;
static SSL_CTX *tls_client_shared;
static void tls_client_init(void) {
 SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
 if(!ctx) return;
 if(SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1 || SSL_CTX_set_default_verify_paths(ctx) != 1) {
  SSL_CTX_free(ctx);
  return;
 }
 SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
 tls_client_shared = ctx;
}
SSL_CTX *tls_client_ctx(void) {
 call_once(&tls_client_once, tls_client_init);
 if(!tls_client_shared || SSL_CTX_up_ref(tls_client_shared) != 1) return nullptr;
 return tls_client_shared;
}
static bool client_tls(webcurl_stream *s, SSL_CTX *ctx, const char *host) {
 static const unsigned char alpn[] = {8, 'h', 't', 't', 'p', '/', '1', '.', '1'};
 s->ssl = SSL_new(ctx);
 if(!s->ssl || !attach_socket_bio(s) || SSL_set_alpn_protos(s->ssl, alpn, sizeof(alpn))) return false;
 X509_VERIFY_PARAM_set_hostflags(SSL_get0_param(s->ssl), X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
 uint8_t raw[16];
 if(inet_pton(AF_INET, host, raw) == 1 || inet_pton(AF_INET6, host, raw) == 1) {
  if(X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(s->ssl), host) != 1) return false;
 } else if(SSL_set_tlsext_host_name(s->ssl, host) != 1 || X509_VERIFY_PARAM_set1_host(SSL_get0_param(s->ssl), host, strlen(host)) != 1) return false;
 SSL_set_connect_state(s->ssl);
 SSL_set_mode(s->ssl, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
 return true;
}
static bool tcp_nodelay(int fd) { return webcurl_set_option(fd, IPPROTO_TCP, TCP_NODELAY, 1) == 0; }
int listener_open(const struct sockaddr *address, socklen_t len, int backlog) {
 int fd = socket(address->sa_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
 if(fd == bad_socket || webcurl_set_option(fd, SOL_SOCKET, SO_REUSEADDR, 1) || bind(fd, address, len) || listen(fd, backlog)) {
  socket_close(fd);
  return bad_socket;
 }
 return fd;
}
webcurl_stream *listener_accept(int fd) {
 int client;
 do { client = accept4(fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC); } while(client == bad_socket && was_interrupted());
 if(client == bad_socket) return nullptr;
 webcurl_stream *s = tcp_nodelay(client) ? calloc(1, sizeof(*s)) : nullptr;
 if(!s) {
  socket_close(client);
  return nullptr;
 }
 s->fd = client;
 s->phase = up;
 return s;
}
static webcurl_stream *connect_fail(webcurl_stream *s, webcurl_result *result, webcurl_result r) {
 *result = r;
 stream_free(s);
 return nullptr;
}
webcurl_stream *stream_connect(const struct sockaddr *address, socklen_t len, SSL_CTX *ctx, const char *host, webcurl_result *result) {
 webcurl_stream *s = calloc(1, sizeof(*s));
 if(!s) {
  *result = wc_nomem;
  return nullptr;
 }
 s->fd = socket(address->sa_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
 if(s->fd == bad_socket || !tcp_nodelay(s->fd)) return connect_fail(s, result, wc_io_error);
 if(host && !client_tls(s, ctx, host)) return connect_fail(s, result, wc_tls_error);
 if(!connect(s->fd, address, len)) {
  s->phase = s->ssl ? handshake : up;
 } else if(errno == EINPROGRESS || errno == EINTR || errno == EALREADY) s->phase = connecting;
 else return connect_fail(s, result, wc_io_error);
 *result = stream_progress(s);
 if(*result != wc_ok && *result != wc_want_read && *result != wc_want_write) return connect_fail(s, result, *result);
 return s;
}
webcurl_result stream_progress(webcurl_stream *s) {
 if(s->phase == connecting) {
  int error = 0;
  if(socket_error(s->fd, &error) || error) return fail(s, wc_io_error);
  struct sockaddr_storage peer;
  socklen_t plen = sizeof(peer);
  if(getpeername(s->fd, (struct sockaddr *)&peer, &plen)) {
   if(errno == ENOTCONN || errno == EINTR) return wc_want_write;
   return fail(s, wc_io_error);
  }
  s->phase = s->ssl ? handshake : up;
 }
 if(s->phase == up) return wc_ok;
 if(s->phase != handshake) return wc_invalid;
 ERR_clear_error();
 int code = SSL_do_handshake(s->ssl);
 webcurl_result r = code == 1 ? wc_ok : ssl_error(s, code);
 if(r == wc_ok) s->phase = up;
 return r;
}
webcurl_result webcurl_stream_read(webcurl_stream *s, uint8_t *buf, size_t cap, size_t *n) {
 *n = 0;
 if(s->read_eof) return wc_eof;
 if(s->phase != up) return wc_invalid;
 if(s->ssl) {
  ERR_clear_error();
  const int code = SSL_read(s->ssl, buf, cap > INT_MAX ? INT_MAX : (int)cap);
  if(code <= 0) return ssl_error(s, code);
  *n = (size_t)code;
  return wc_ok;
 }
 const ssize_t r = socket_read(s->fd, buf, cap);
 if(r > 0) {
  *n = (size_t)r;
  return wc_ok;
 }
 if(!r) {
  s->read_eof = true;
  return wc_eof;
 }
 return would_block() ? wc_want_read : fail(s, wc_io_error);
}
webcurl_result webcurl_stream_write(webcurl_stream *s, webcurl_bytes data, size_t *n) {
 *n = 0;
 if(s->phase != up) return wc_invalid;
 if(!data.len) return wc_ok;
 if(s->ssl) {
  ERR_clear_error();
  const int code = SSL_write(s->ssl, data.data, data.len > INT_MAX ? INT_MAX : (int)data.len);
  if(code <= 0) return ssl_error(s, code);
  *n = (size_t)code;
  return wc_ok;
 }
 const ssize_t r = socket_write(s->fd, data.data, data.len);
 if(r > 0) {
  *n = (size_t)r;
  return wc_ok;
 }
 return r < 0 && would_block() ? wc_want_write : fail(s, wc_io_error);
}
webcurl_result webcurl_stream_wait(webcurl_stream *s, webcurl_result interest, int64_t deadline) {
 if(interest == wc_want_read && s->ssl && SSL_pending(s->ssl) > 0) return wc_ok;
 struct pollfd f = {.fd = s->fd, .events = interest == wc_want_read ? POLLIN : POLLOUT};
 for(;;) {
  int64_t now = webcurl_now_ms();
  if(now >= deadline) return wc_timeout;
  int64_t left = deadline - now;
  int code = poll(&f, 1, left > INT_MAX ? INT_MAX : (int)left);
  if(code > 0) return f.revents & POLLNVAL ? wc_io_error : wc_ok;
  if(code < 0 && !was_interrupted()) return wc_io_error;
 }
}
bool stream_is_tls(const webcurl_stream *s) { return s->ssl; }
