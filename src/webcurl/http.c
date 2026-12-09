// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "internal.h"
#include "http-syntax.h"
#include <openssl/crypto.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static bool target(webcurl_bytes v) {
 if(!v.data || !v.len || (v.data[0] != '/' && !(v.len == 1 && v.data[0] == '*'))) return false;
 for(size_t i = 0; i < v.len; ++i)
  if(v.data[i] <= 32 || v.data[i] >= 127 || v.data[i] == '#') return false;
 return true;
}
size_t webcurl_http_find(const webcurl_http_head *h, const char *name, webcurl_bytes *v) {
 if(v) *v = (webcurl_bytes){};
 size_t n = 0;
 for(size_t i = 0; i < h->field_count; ++i)
  if(web_ci(h->fields[i].name, name)) {
   if(!n && v) *v = h->fields[i].value;
   ++n;
  }
 return n;
}
bool http_has_token(webcurl_bytes v, const char *name) {
 while(v.len)
  if(web_ci(http_next_item(&v), name)) return true;
 return false;
}
static size_t eol(const uint8_t *p, size_t n) {
 const uint8_t *end = memchr(p, '\r', n);
 return end ? (size_t)(end - p) : SIZE_MAX;
}
static bool start(webcurl_http *p, webcurl_bytes v) {
 webcurl_http_head *h = &p->head;
 if(h->request) {
  size_t i = 0, j;
  while(i < v.len && v.data[i] != ' ') ++i;
  if(i == v.len) return false;
  h->method = web_bytes(v.data, i);
  j = ++i;
  while(j < v.len && v.data[j] != ' ') ++j;
  if(j == v.len) return false;
  h->target = web_bytes(v.data + i, j - i);
  webcurl_bytes ver = web_bytes(v.data + j + 1, v.len - j - 1);
  if(!http_token(h->method) || !target(h->target) || (!web_equal(ver, web_literal("HTTP/1.1")) && !web_equal(ver, web_literal("HTTP/1.0")))) return false;
  h->minor_version = (unsigned)(ver.data[7] - '0');
 } else {
  if(p->allow_icy && !p->reply_to_head && web_equal(v, web_literal("ICY 200 OK"))) {
   h->status = 200;
   h->minor_version = 0;
   h->icy = true;
   return true;
  }
  if(v.len < 12 || memcmp(v.data, "HTTP/1.", 7) || (v.data[7] != '0' && v.data[7] != '1') || v.data[8] != ' ' || !ascii_digit(v.data[9]) || !ascii_digit(v.data[10]) ||
     !ascii_digit(v.data[11]) || (v.len > 12 && v.data[12] != ' ') || !http_value(v))
   return false;
  h->minor_version = (unsigned)(v.data[7] - '0');
  h->status = (unsigned)(v.data[9] - '0') * 100U + (unsigned)(v.data[10] - '0') * 10U + (unsigned)(v.data[11] - '0');
  if(h->status < 100 || h->status > 599) return false;
 }
 return true;
}
static webcurl_result parse(webcurl_http *p) {
 webcurl_http_head *h = &p->head;
 size_t pos = eol(p->buf, p->len);
 if(pos == SIZE_MAX || !start(p, web_bytes(p->buf, pos))) return wc_invalid;
 pos += 2;
 while(pos < p->len) {
  size_t n = eol(p->buf + pos, p->len - pos);
  if(n == SIZE_MAX) return wc_invalid;
  if(!n) {
   pos += 2;
   break;
  }
  if(h->field_count == http_max_fields) return wc_limit;
  size_t colon = 0;
  while(colon < n && p->buf[pos + colon] != ':') ++colon;
  if(colon == n) return wc_invalid;
  webcurl_field f = {web_bytes(p->buf + pos, colon), http_trim_ows(web_bytes(p->buf + pos + colon + 1, n - colon - 1))};
  if(!http_token(f.name) || !http_value(f.value)) return wc_invalid;
  p->fields[h->field_count++] = f;
  pos += n + 2;
 }
 if(pos != p->len) return wc_invalid;
 webcurl_bytes cl, te, host;
 size_t nc = webcurl_http_find(h, "Content-Length", &cl), nt = webcurl_http_find(h, "Transfer-Encoding", &te), nh = webcurl_http_find(h, "Host", &host);
 if(nc > 1 || nt > 1 || (nc && nt) || nh > 1 || (h->request && h->minor_version == 1 && (nh != 1 || !host.len))) return wc_invalid;
 if(nc && !ascii_uint(cl.data, cl.len, 10, UINT64_MAX, &h->content_length)) return wc_invalid;
 if(nt && (h->minor_version != 1 || !web_ci(te, "chunked"))) return wc_invalid;
 h->has_length = nc != 0;
 h->chunked = nt != 0;
 bool forbidden = !h->request && (h->status < 200 || h->status == 204);
 if(forbidden && (nc || nt)) return wc_invalid;
 if(forbidden || (!h->request && (h->status == 304 || p->reply_to_head)) || (h->request && !nc && !nt)) p->state = http_done;
 else if(nt) p->state = http_chunk_size;
 else if(nc) {
  if(h->content_length > p->limit) return wc_limit;
  p->left = h->content_length;
  p->state = p->left ? http_fixed : http_done;
 } else {
  h->close_delimited = true;
  p->state = http_until_eof;
 }
 p->ready = true;
 return wc_headers;
}
void http_allow_icy(webcurl_http *p) {
 if(!p->head.request) p->allow_icy = true;
}
void webcurl_http_reset(webcurl_http *p, bool reply_to_head) {
 bool request = p->head.request;
 if(p->buf && p->allocated > 4096) {
  free(p->buf);
  p->buf = nullptr;
  p->allocated = 0;
 }
 p->head = (typeof(p->head)){};
 p->head.request = request;
 p->head.fields = p->fields;
 p->len = p->line_len = p->trailer_bytes = p->crlf = 0;
 p->total = p->left = 0;
 p->state = http_head_state;
 p->ready = false;
 p->reply_to_head = reply_to_head;
}
const webcurl_http_head *http_get_head(const webcurl_http *p) { return p->ready && p->state != http_bad ? &p->head : nullptr; }
static webcurl_result fail(webcurl_http *p, webcurl_result r) {
 p->state = http_bad;
 return r;
}
static bool line_byte(const uint8_t *buf, size_t len, uint8_t c) { return c && !(c == '\n' && (!len || buf[len - 1] != '\r')) && !(len && buf[len - 1] == '\r' && c != '\n'); }
static bool chunk_line(webcurl_bytes line, uint64_t *size) {
 size_t end = 0;
 while(end < line.len && line.data[end] != ';' && line.data[end] != ' ' && line.data[end] != '\t') ++end;
 if(!ascii_uint(line.data, end, 16, UINT64_MAX, size)) return false;
 size_t pos = end;
 while(pos < line.len) {
  while(pos < line.len && (line.data[pos] == ' ' || line.data[pos] == '\t')) ++pos;
  if(pos == line.len) return false;
  if(line.data[pos++] != ';') return false;
  while(pos < line.len && (line.data[pos] == ' ' || line.data[pos] == '\t')) ++pos;
  size_t start = pos;
  while(pos < line.len && line.data[pos] != '=' && line.data[pos] != ';' && line.data[pos] != ' ' && line.data[pos] != '\t') ++pos;
  if(!http_token(web_bytes(line.data + start, pos - start))) return false;
  size_t ws = pos;
  while(pos < line.len && (line.data[pos] == ' ' || line.data[pos] == '\t')) ++pos;
  if(pos == line.len) return pos == ws;
  if(line.data[pos] != '=') continue;
  ++pos;
  while(pos < line.len && (line.data[pos] == ' ' || line.data[pos] == '\t')) ++pos;
  if(pos == line.len) return false;
  if(line.data[pos] == '"') {
   ++pos;
   bool closed = false;
   while(pos < line.len) {
    uint8_t c = line.data[pos++];
    if(c == '"') {
     closed = true;
     break;
    }
    if(c == '\\') {
     if(pos == line.len) return false;
     c = line.data[pos++];
    }
    if((c < 32 && c != '\t') || c == 127) return false;
   }
   if(!closed) return false;
  } else {
   start = pos;
   while(pos < line.len && line.data[pos] != ';' && line.data[pos] != ' ' && line.data[pos] != '\t') ++pos;
   if(!http_token(web_bytes(line.data + start, pos - start))) return false;
  }
 }
 return true;
}
static bool valid_trailer(webcurl_bytes line) {
 size_t n = 0;
 while(n < line.len && line.data[n] != ':') ++n;
 if(n == line.len) return false;
 webcurl_bytes name = web_bytes(line.data, n);
 if(!http_token(name) || !http_value(web_bytes(line.data + n + 1, line.len - n - 1))) return false;
 static const char *forbidden[] = {"Content-Length", "Transfer-Encoding", "Host",          "Connection",         "Trailer", "Upgrade", "Content-Encoding",
                                   "Content-Type",   "Content-Range",     "Authorization", "Proxy-Authorization"};
 for(size_t i = 0; i < (_Countof(forbidden)); ++i)
  if(web_ci(name, forbidden[i])) return false;
 return true;
}
static bool reserve_head(webcurl_http *p, size_t needed) {
 if(needed <= p->allocated) return true;
 const size_t capacity = grow_count(p->allocated, needed, 1024, p->cap);
 uint8_t *buf = malloc(capacity);
 if(!buf) return false;
 if(p->buf) {
  memcpy(buf, p->buf, p->len);
  free(p->buf);
 }
 p->buf = buf;
 p->allocated = capacity;
 return true;
}
webcurl_result webcurl_http_feed(webcurl_http *p, webcurl_bytes in, size_t *used, webcurl_bytes *body) {
 *used = 0;
 *body = (webcurl_bytes){};
 for(;;) {
  if(p->state == http_bad) return wc_invalid;
  if(p->state == http_done) return wc_done;
  if(*used == in.len) return wc_more;
  if(p->state == http_head_state) {
   size_t available = in.len - *used;
   size_t room = p->cap - p->len;
   if(!room) return fail(p, wc_limit);
   if(available > room) available = room;
   const uint8_t *src = in.data + *used;
   const uint8_t *lf = memchr(src, '\n', available);
   size_t count = lf ? (size_t)(lf - src) + 1 : available;
   if(memchr(src, 0, count)) return fail(p, wc_invalid);
   if(p->len && p->buf[p->len - 1] == '\r' && src[0] != '\n') return fail(p, wc_invalid);
   const uint8_t *cr = memchr(src, '\r', count);
   if(cr && ((size_t)(cr - src) + 1 < count && (cr[1] != '\n' || cr + 2 != src + count))) return fail(p, wc_invalid);
   if(lf && (count == 1 ? (!p->len || p->buf[p->len - 1] != '\r') : src[count - 2] != '\r')) return fail(p, wc_invalid);
   if(!reserve_head(p, p->len + count)) return fail(p, wc_nomem);
   memcpy(p->buf + p->len, src, count);
   p->len += count;
   *used += count;
   if(lf && p->len >= 4 && !memcmp(p->buf + p->len - 4, "\r\n\r\n", 4)) {
    webcurl_result r = parse(p);
    return r == wc_headers ? r : fail(p, r);
   }
   if(p->len == p->cap) return fail(p, wc_limit);
  } else if(p->state == http_fixed || p->state == http_chunk_data || p->state == http_until_eof) {
   size_t n = in.len - *used;
   if(p->state != http_until_eof && p->left < n) n = (size_t)p->left;
   if((uint64_t)n > p->limit - p->total) return fail(p, wc_limit);
   *body = web_bytes(in.data + *used, n);
   *used += n;
   p->total += n;
   if(p->state != http_until_eof) {
    p->left -= n;
    if(!p->left) p->state = p->state == http_fixed ? http_done : http_chunk_end;
   }
   return wc_body;
  } else if(p->state == http_chunk_end) {
   if(in.data[(*used)++] != (p->crlf ? '\n' : '\r')) return fail(p, wc_invalid);
   if(++p->crlf == 2) {
    p->crlf = 0;
    p->state = http_chunk_size;
   }
  } else {
   if(p->state == http_trailer && ++p->trailer_bytes > p->cap) return fail(p, wc_limit);
   if(p->line_len == sizeof(p->line)) return fail(p, wc_limit);
   uint8_t c = in.data[(*used)++];
   if(!line_byte(p->line, p->line_len, c)) return fail(p, wc_invalid);
   p->line[p->line_len++] = c;
   if(c != '\n') {
    if(p->line_len == sizeof(p->line) || (p->state == http_trailer && p->trailer_bytes == p->cap)) return fail(p, wc_limit);
    continue;
   }
   webcurl_bytes line = web_bytes(p->line, p->line_len - 2);
   if(p->state == http_trailer) {
    if(!line.len) p->state = http_done;
    else if(!valid_trailer(line)) return fail(p, wc_invalid);
    else if(p->trailer_bytes == p->cap) return fail(p, wc_limit);
   } else {
    if(!chunk_line(line, &p->left)) return fail(p, wc_invalid);
    if(p->left > p->limit - p->total) return fail(p, wc_limit);
    p->state = p->left ? http_chunk_data : http_trailer;
   }
   p->line_len = 0;
  }
 }
}
webcurl_result webcurl_http_finish(webcurl_http *p) {
 if(p->state == http_until_eof) p->state = http_done;
 return p->state == http_done ? wc_done : fail(p, wc_invalid);
}
static bool append(uint8_t *out, size_t cap, size_t *pos, webcurl_bytes v) {
 if(v.len > cap - *pos) return false;
 if(v.len) memcpy(out + *pos, v.data, v.len);
 *pos += v.len;
 return true;
}
webcurl_result webcurl_http_format(bool request, webcurl_bytes method, webcurl_bytes path, unsigned status, webcurl_bytes reason, const webcurl_field *fields, size_t count,
                                   const webcurl_field *extra, size_t extra_count, bool add_length, uint64_t length, uint8_t *out, size_t cap, size_t *written) {
 *written = 0;
 if(count > http_max_fields || extra_count > http_max_fields - count) return wc_invalid;
 unsigned hosts = 0;
 for(size_t i = 0; i < count + extra_count; ++i) {
  const webcurl_field *field = i < count ? &fields[i] : &extra[i - count];
  if(!http_token(field->name) || !http_value(field->value) || web_ci(field->name, "Content-Length") || web_ci(field->name, "Transfer-Encoding")) return wc_invalid;
  if(web_ci(field->name, "Host") && (!http_trim_ows(field->value).len || ++hosts > 1)) return wc_invalid;
 }
 size_t pos = 0;
#define put(x) \
 do { \
  if(!append(out, cap, &pos, (x))) return wc_limit; \
 } while(0)
 if(request) {
  if(hosts != 1 || !http_token(method) || !target(path)) return wc_invalid;
  put(method);
  put(web_literal(" "));
  put(path);
  put(web_literal(" HTTP/1.1\r\n"));
 } else {
  if(status < 100 || status > 599 || !http_value(reason) || (add_length && (status < 200 || status == 204))) return wc_invalid;
  char code[16];
  int n = snprintf(code, sizeof(code), "HTTP/1.1 %03u ", status);
  if(n < 0 || (size_t)n >= sizeof(code)) return wc_invalid;
  put(web_bytes(code, (size_t)n));
  put(reason);
  put(web_literal("\r\n"));
 }
 for(size_t i = 0; i < count + extra_count; ++i) {
  const webcurl_field *field = i < count ? &fields[i] : &extra[i - count];
  put(field->name);
  put(web_literal(": "));
  put(field->value);
  put(web_literal("\r\n"));
 }
 if(add_length) {
  char line[64];
  int n = snprintf(line, sizeof(line), "Content-Length: %llu\r\n", (unsigned long long)length);
  if(n < 0 || (size_t)n >= sizeof(line)) return wc_invalid;
  put(web_bytes(line, (size_t)n));
 }
 put(web_literal("\r\n"));
#undef put
 *written = pos;
 return wc_ok;
}
void *http_peer_create(webcurl_stream *stream, bool request, size_t max_head, uint64_t max_body, size_t fixed, size_t read, size_t write) {
 size_t allocation;
 http_peer *peer = ckd_add(&allocation, fixed, read) || ckd_add(&allocation, allocation, write) ? nullptr : malloc(allocation);
 if(!peer) {
  stream_free(stream);
  return nullptr;
 }
 const size_t fields = offsetof(http_peer, parser.fields);
 const size_t after = fields + sizeof(peer->parser.fields);
 memset(peer, 0, fields);
 memset((uint8_t *)peer + after, 0, fixed - after);
 peer->stream = stream;
 peer->read_cap = read;
 peer->read = (uint8_t *)peer + fixed + write;
 if(max_head >= 16 && max_head <= http_max_head) {
  peer->parser.cap = max_head;
  peer->parser.limit = max_body;
  peer->parser.head.request = request;
  webcurl_http_reset(&peer->parser, false);
  return peer;
 }
 http_peer_free(peer);
 return nullptr;
}
void http_peer_free(http_peer *peer) {
 if(!peer) return;
 stream_free(peer->stream);
 free(peer->parser.buf);
 free(peer);
}
webcurl_result http_events(http_peer *peer, webcurl_bytes *body, unsigned *interim, bool reply_to_head, bool upgrade) {
 for(unsigned i = 0; i < 8; ++i) {
  const webcurl_result result = http_read(peer, body);
  if(result == wc_ok) continue;
  if(result == wc_headers && interim) {
   const unsigned status = http_get_head(&peer->parser)->status;
   if(status < 200 && status != 101) {
    if(++*interim > 8) return wc_invalid;
    webcurl_http_reset(&peer->parser, reply_to_head);
    continue;
   }
   if(status == 101 && !upgrade) return wc_invalid;
  }
  return result;
 }
 return wc_more;
}
