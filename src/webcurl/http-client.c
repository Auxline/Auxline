// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>
enum client_state { idle, conn, sendhead, send_body, receive, httpdone, failed };
struct webcurl_http_client {
 http_peer peer;
 uint8_t *request;
 size_t request_cap, request_len, sent;
 webcurl_bytes body;
 enum client_state state;
 bool head_request, reusable, request_close;
 unsigned informational;
 uint8_t storage[];
};
static webcurl_result fail(webcurl_http_client *c, webcurl_result r) {
 c->state = failed;
 c->reusable = false;
 c->body = (webcurl_bytes){};
 return r;
}
webcurl_http_client *http_client_create(webcurl_stream *stream, size_t max_head, uint64_t max_body, size_t max_request, size_t read_capacity) {
 webcurl_http_client *c = http_peer_create(stream, false, max_head, max_body, sizeof(*c), read_capacity, 0);
 if(c) c->request_cap = max_request;
 return c;
}
webcurl_result client_allow_icy(webcurl_http_client *c) {
 if(c->state != idle) return wc_invalid;
 http_allow_icy(&c->peer.parser);
 return wc_ok;
}
static void release_request(webcurl_http_client *c) {
 free(c->request);
 c->request = nullptr;
 c->request_len = 0;
}
void http_client_free(webcurl_http_client *c) {
 if(!c) return;
 release_request(c);
 http_peer_free(&c->peer);
}
webcurl_result http_client_begin(webcurl_http_client *c, const webcurl_request *r) {
 if(c->state != idle && (c->state != httpdone || !c->reusable)) return wc_invalid;
 bool close = false;
 for(size_t i = 0; i < r->field_count; ++i) {
  if(web_ci(r->fields[i].name, "Expect") || web_ci(r->fields[i].name, "Upgrade")) return wc_invalid;
  if(web_ci(r->fields[i].name, "Connection") && http_has_token(r->fields[i].value, "close")) close = true;
 }
 release_request(c);
 const bool head_request = web_equal(r->method, web_literal("HEAD"));
 const bool add_length = r->body.len != 0 || (!head_request && !web_equal(r->method, web_literal("GET")));
 const size_t spare = c->peer.read_cap - c->peer.len;
 size_t capacity = c->request_cap < 1024 ? c->request_cap : 1024;
 bool borrow = spare >= capacity;
 if(borrow) capacity = spare < c->request_cap ? spare : c->request_cap;
 for(;;) {
  uint8_t *head = c->storage + c->peer.len;
  if(!borrow) {
   c->request = malloc(capacity);
   if(!c->request) return wc_nomem;
   head = c->request;
  }
  const webcurl_result result =
  webcurl_http_format(true, r->method, r->target, 0, (webcurl_bytes){}, r->fields, r->field_count, nullptr, 0, add_length, r->body.len, head, capacity, &c->request_len);
  if(result == wc_ok) break;
  release_request(c);
  if(result != wc_limit || capacity == c->request_cap) return result;
  borrow = false;
  capacity = capacity > c->request_cap / 2U ? c->request_cap : capacity * 2U;
 }
 c->sent = 0;
 c->body = r->body;
 c->head_request = head_request;
 c->request_close = close;
 c->informational = 0;
 c->reusable = false;
 webcurl_http_reset(&c->peer.parser, c->head_request);
 c->state = conn;
 return wc_ok;
}
webcurl_result http_client_step(webcurl_http_client *c, webcurl_bytes *body) {
 *body = (webcurl_bytes){};
 if(c->state == httpdone) return wc_done;
 if(c->state == idle || c->state == failed) return wc_invalid;
 if(c->state == conn) {
  webcurl_result r = stream_progress(c->peer.stream);
  if(r != wc_ok) return web_pending(r) ? r : fail(c, r);
  c->state = sendhead;
 }
 if(c->state == sendhead) {
  const uint8_t *head = c->request ? c->request : c->storage + c->peer.len;
  webcurl_result r = http_send(c->peer.stream, web_bytes(head, c->request_len), &c->sent);
  if(r != wc_done) return web_pending(r) || r == wc_more ? r : fail(c, r);
  release_request(c);
  c->sent = 0;
  c->state = send_body;
 }
 if(c->state == send_body) {
  webcurl_result r = http_send(c->peer.stream, c->body, &c->sent);
  if(r != wc_done) return web_pending(r) || r == wc_more ? r : fail(c, r);
  c->body = (webcurl_bytes){};
  c->peer.pos = c->peer.len = 0;
  c->state = receive;
 }
 const webcurl_result r = http_events(&c->peer, body, &c->informational, c->head_request, false);
 if(r == wc_headers) {
  const webcurl_http_head *h = http_get_head(&c->peer.parser);
  c->reusable = !c->request_close && !h->icy && !h->close_delimited && http_keep(h);
  return r;
 }
 if(r == wc_done || r == wc_eof) {
  if(r == wc_eof) {
   c->reusable = false;
   if(webcurl_http_finish(&c->peer.parser) != wc_done) return fail(c, wc_invalid);
  } else if(c->peer.pos != c->peer.len) {
   return fail(c, wc_invalid);
  }
  c->state = httpdone;
  return wc_done;
 }
 return r == wc_body || r == wc_more || web_pending(r) ? r : fail(c, r);
}
const webcurl_http_head *http_client_head(const webcurl_http_client *c) { return c ? http_get_head(&c->peer.parser) : nullptr; }
bool http_client_reusable(const webcurl_http_client *c) { return c->state == httpdone && c->reusable; }
int http_client_fd(const webcurl_http_client *c) { return webcurl_stream_fd(c->peer.stream); }
