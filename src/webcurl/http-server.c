// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>
enum server_state { conn, receive, request_done, sendhead, send_body, upgraded, closed, failed };
struct http_server_conn {
 http_peer peer;
 size_t response_cap, response_len, sent;
 webcurl_bytes body;
 enum server_state state;
 bool keep, upgrade;
 uint8_t storage[];
};
static webcurl_result fail(http_server_conn *c, webcurl_result r) {
 c->state = failed;
 c->body = (webcurl_bytes){};
 return r;
}
http_server_conn *http_server_create(webcurl_stream *s, size_t max_head, uint64_t max_body, size_t reply_cap, size_t read_capacity) {
 http_server_conn *c = http_peer_create(s, true, max_head, max_body, sizeof(*c), read_capacity, reply_cap);
 if(c) c->response_cap = reply_cap;
 return c;
}
void http_server_free(http_server_conn *c) {
 if(c) http_peer_free(&c->peer);
}
int http_server_fd(const http_server_conn *c) { return webcurl_stream_fd(c->peer.stream); }
const webcurl_http_head *http_server_head(const http_server_conn *c) { return http_get_head(&c->peer.parser); }
webcurl_result http_receive(http_server_conn *c, webcurl_bytes *body) {
 *body = (webcurl_bytes){};
 if(c->state == request_done) return wc_done;
 if(c->state == conn) {
  webcurl_result r = stream_progress(c->peer.stream);
  if(r != wc_ok) return web_pending(r) ? r : fail(c, r);
  c->state = receive;
 }
 if(c->state != receive) return wc_invalid;
 const webcurl_result r = http_events(&c->peer, body, nullptr, false, false);
 if(r == wc_done) c->state = request_done;
 return r == wc_headers || r == wc_body || r == wc_done || r == wc_more || web_pending(r) ? r : fail(c, r);
}
static void start_reply(http_server_conn *c, size_t length, webcurl_bytes body, bool keep, bool upgrade) {
 c->response_len = length;
 c->body = body;
 c->keep = keep;
 c->upgrade = upgrade;
 c->sent = 0;
 c->state = sendhead;
}
webcurl_result http_respond(http_server_conn *c, unsigned status, webcurl_bytes reason, webcurl_bytes mime, webcurl_bytes body, bool close) {
 if((c->state != request_done && c->state != receive) || status < 200 || status > 599) return wc_invalid;
 const webcurl_http_head *h = http_get_head(&c->peer.parser);
 if(!h) return wc_invalid;
 if(c->state == receive) close = true;
 bool head = web_equal(h->method, web_literal("HEAD"));
 bool no_body = status == 204 || status == 304;
 if(no_body && body.len) return wc_invalid;
 bool keep = !close && http_keep(h);
 const webcurl_field type = {web_literal("Content-Type"), mime}, connection = {web_literal("Connection"), web_literal(keep ? "keep-alive" : "close")};
 const bool extra = !keep || h->minor_version == 0;
 size_t n = 0;
 const webcurl_result r = webcurl_http_format(false, (webcurl_bytes){}, (webcurl_bytes){}, status, reason, &type, 1, extra ? &connection : nullptr, extra, !no_body, body.len,
                                              c->storage, c->response_cap, &n);
 if(r != wc_ok) return r;
 start_reply(c, n, (head || no_body) ? (webcurl_bytes){} : body, keep, false);
 return wc_ok;
}
webcurl_result http_upgrade(http_server_conn *c, webcurl_bytes protocol) {
 if(c->state != request_done) return wc_invalid;
 size_t n = 0;
 webcurl_result r = ws_server_reply(http_get_head(&c->peer.parser), protocol, c->storage, c->response_cap, &n);
 if(r != wc_ok) return r;
 start_reply(c, n, (webcurl_bytes){}, false, true);
 return wc_ok;
}
webcurl_result http_server_flush(http_server_conn *c) {
 if(c->state == upgraded || c->state == closed) return wc_done;
 if(c->state == sendhead) {
  webcurl_result r = http_send(c->peer.stream, web_bytes(c->storage, c->response_len), &c->sent);
  if(r != wc_done) return web_pending(r) || r == wc_more ? r : fail(c, r);
  c->response_len = c->sent = 0;
  if(c->upgrade) {
   c->state = upgraded;
   return wc_done;
  }
  c->state = send_body;
 }
 if(c->state != send_body) return wc_invalid;
 webcurl_result r = http_send(c->peer.stream, c->body, &c->sent);
 if(r != wc_done) return web_pending(r) || r == wc_more ? r : fail(c, r);
 c->body = (webcurl_bytes){};
 c->sent = 0;
 if(c->keep) webcurl_http_reset(&c->peer.parser, false);
 c->state = c->keep ? receive : closed;
 return wc_done;
}
ws_link *http_take_ws(http_server_conn *c, size_t max_message, size_t queue_capacity, size_t read_capacity) {
 if(c->state != upgraded) return nullptr;
 c->state = closed;
 return http_peer_ws(&c->peer, wc_ws_server, max_message, queue_capacity, read_capacity);
}
bool http_reusable(const http_server_conn *c) { return c->state == receive; }
