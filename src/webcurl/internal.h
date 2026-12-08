// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include "webcurl.h"
#include <string.h>
static inline webcurl_bytes web_bytes(const void *p, size_t n) { return (webcurl_bytes){p, n}; }
static inline webcurl_bytes web_literal(const char *p) { return web_bytes(p, strlen(p)); }
static inline bool web_equal(webcurl_bytes a, webcurl_bytes b) { return a.len == b.len && !memcmp(a.data, b.data, a.len); }
static inline bool web_pending(webcurl_result r) { return r == wc_want_read || r == wc_want_write; }
static inline bool web_ci(webcurl_bytes v, const char *s) {
 size_t n = strlen(s);
 return v.len == n && ascii_eq(v.data, s, n);
}
webcurl_result ws_feed_mutable(webcurl_ws *p, uint8_t *data, size_t length, size_t *used, webcurl_ws_event *event);
enum parse_state { http_head_state, http_fixed, http_until_eof, http_chunk_size, http_chunk_data, http_chunk_end, http_trailer, http_done, http_bad };
struct webcurl_http {
 webcurl_http_head head;
 webcurl_field fields[http_max_fields];
 size_t cap, allocated, len, line_len, trailer_bytes;
 uint8_t line[1024];
 uint64_t limit, total, left;
 unsigned crlf;
 bool reply_to_head, ready, allow_icy;
 enum parse_state state;
 uint8_t *buf;
};
typedef struct http_peer {
 webcurl_stream *stream;
 webcurl_http parser;
 uint8_t *read;
 size_t read_cap, pos, len;
} http_peer;
[[nodiscard]] void *http_peer_create(webcurl_stream *stream, bool request, size_t max_head, uint64_t max_body, size_t fixed, size_t read, size_t write);
void http_peer_free(http_peer *peer);
static inline bool http_keep(const webcurl_http_head *h) {
 bool close = false, keep = false;
 for(size_t i = 0; i < h->field_count; ++i) {
  if(!web_ci(h->fields[i].name, "Connection")) continue;
  close |= http_has_token(h->fields[i].value, "close");
  keep |= http_has_token(h->fields[i].value, "keep-alive");
 }
 return !close && (h->minor_version == 1 || keep);
}
void http_allow_icy(webcurl_http *p);
void webcurl_http_reset(webcurl_http *p, bool reply_to_head);
[[nodiscard]] const webcurl_http_head *http_get_head(const webcurl_http *p);
webcurl_result webcurl_http_feed(webcurl_http *p, webcurl_bytes input, size_t *used, webcurl_bytes *body);
static inline webcurl_result http_read(http_peer *peer, webcurl_bytes *body) {
 size_t used = 0;
 const webcurl_result r = webcurl_http_feed(&peer->parser, web_bytes(peer->read + peer->pos, peer->len - peer->pos), &used, body);
 peer->pos += used;
 if(r != wc_more) return r;
 if(peer->pos != peer->len) return wc_invalid;
 peer->pos = peer->len = 0;
 return webcurl_stream_read(peer->stream, peer->read, peer->read_cap, &peer->len);
}
webcurl_result http_events(http_peer *peer, webcurl_bytes *body, unsigned *interim, bool reply_to_head, bool upgrade);
static inline webcurl_result http_send(webcurl_stream *s, webcurl_bytes part, size_t *sent) {
 if(*sent == part.len) return wc_done;
 size_t n = 0;
 const webcurl_result r = webcurl_stream_write(s, web_bytes(part.data + *sent, part.len - *sent), &n);
 if(r != wc_ok) return r;
 if(!n || n > part.len - *sent) return wc_io_error;
 *sent += n;
 return *sent == part.len ? wc_done : wc_more;
}
webcurl_result webcurl_http_finish(webcurl_http *p);
webcurl_result webcurl_http_format(bool request, webcurl_bytes method, webcurl_bytes target, unsigned status, webcurl_bytes reason, const webcurl_field *fields, size_t count,
                                   const webcurl_field *extra, size_t extra_count, bool add_length, uint64_t length, uint8_t *out, size_t cap, size_t *written);
[[nodiscard]] webcurl_ws *webcurl_ws_create(webcurl_ws_role role, size_t max_message);
void webcurl_ws_free(webcurl_ws *p);
webcurl_result webcurl_ws_frame(webcurl_ws_role role, uint8_t opcode, webcurl_bytes data, uint8_t *out, size_t cap, size_t *written);
bool ws_client_key(char out[25]);
bool ws_server_handshake(const webcurl_http_head *head, char accept[29]);
bool ws_client_handshake(const webcurl_http_head *head, webcurl_bytes key);
webcurl_result ws_client_request(webcurl_bytes host, webcurl_bytes target, char key[25], uint8_t *out, size_t cap, size_t *written);
webcurl_result ws_server_reply(const webcurl_http_head *head, webcurl_bytes protocol, uint8_t *out, size_t cap, size_t *written);
[[nodiscard]] ws_link *ws_create_prefed(webcurl_stream *stream, webcurl_ws_role role, size_t max_message, size_t queue_capacity, size_t read_capacity, webcurl_bytes initial);
bool stream_is_tls(const webcurl_stream *stream);
static inline ws_link *http_peer_ws(http_peer *peer, webcurl_ws_role role, size_t max_message, size_t queue_capacity, size_t read_capacity) {
 if(!peer->stream || peer->len - peer->pos > read_capacity) return nullptr;
 webcurl_stream *stream = peer->stream;
 peer->stream = nullptr;
 return ws_create_prefed(stream, role, max_message, queue_capacity, read_capacity, web_bytes(peer->read + peer->pos, peer->len - peer->pos));
}
