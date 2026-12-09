// SPDX-License-Identifier: Apache-2.0
#include "byte-order.h"
#include "grow.h"
#include "utf8.h"
#include "internal.h"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdlib.h>
#include <string.h>
struct webcurl_ws {
 webcurl_ws_role role;
 size_t limit, len, cap, header_len, header_need, control_len;
 uint8_t header[14], control[125], mask[4], opcode, message_opcode;
 uint8_t *message;
 uint64_t left, offset;
 bool fin, masked, fragmented, active, delivered, closed, bad;
};
static void mask_copy(uint8_t *dst, const uint8_t *src, size_t n, const uint8_t mask[4], size_t offset) {
 uint8_t pattern[8];
 for(size_t i = 0; i < 8; ++i) pattern[i] = mask[(offset + i) & 3U];
 uint64_t key;
 memcpy(&key, pattern, sizeof(key));
 size_t i = 0;
 for(; n - i >= 8; i += 8) {
  uint64_t word;
  memcpy(&word, src + i, sizeof(word));
  word ^= key;
  memcpy(dst + i, &word, sizeof(word));
 }
 for(; i < n; ++i) dst[i] = src[i] ^ pattern[i & 3U];
}
static bool close_payload(webcurl_bytes v) {
 if(!v.len) return true;
 if(v.len == 1) return false;
 return ws_code_valid(read_be16(v.data)) && utf8_valid(v.data + 2, v.len - 2);
}
static bool opcode_ok(uint8_t c) { return c == 0 || c == 1 || c == 2 || c == 8 || c == 9 || c == 10; }
webcurl_ws *webcurl_ws_create(webcurl_ws_role role, size_t max_message) {
 if(!max_message) return nullptr;
 webcurl_ws *p = calloc(1, sizeof(*p));
 if(p) {
  p->role = role;
  p->limit = max_message;
  p->header_need = 2;
 }
 return p;
}
void webcurl_ws_free(webcurl_ws *p) {
 if(!p) return;
 free(p->message);
 free(p);
}
static webcurl_result fail(webcurl_ws *p, webcurl_result r) {
 p->bad = true;
 return r;
}
static webcurl_result reserve(webcurl_ws *p, size_t n) {
 if(n > p->limit - p->len) return wc_limit;
 size_t need = p->len + n;
 if(need <= p->cap) return wc_ok;
 uint8_t *next = grow_array(p->message, &p->cap, need, 1024, p->limit, 1);
 if(!next) return wc_nomem;
 p->message = next;
 return wc_ok;
}
static webcurl_result begin(webcurl_ws *p) {
 uint8_t a = p->header[0], z = p->header[1];
 p->fin = (a & 128U) != 0;
 p->opcode = a & 15U;
 p->masked = (z & 128U) != 0;
 if((a & 112U) || !opcode_ok(p->opcode) || p->masked != (p->role == wc_ws_server)) return wc_invalid;
 uint64_t n = z & 127U;
 size_t pos = 2;
 if(n == 126) {
  n = read_be16(p->header + 2);
  pos += 2;
  if(n < 126) return wc_invalid;
 } else if(n == 127) {
  if(p->header[2] & 128U) return wc_invalid;
  n = read_be(p->header + pos, 8);
  pos += 8;
  if(n <= 65535) return wc_invalid;
 }
 if(p->masked) memcpy(p->mask, p->header + pos, 4);
 if(p->opcode >= 8) {
  if(!p->fin || n > 125) return wc_invalid;
  p->control_len = 0;
 } else {
  if(!p->opcode) {
   if(!p->fragmented) return wc_invalid;
  } else {
   if(p->fragmented) return wc_invalid;
   p->message_opcode = p->opcode;
   p->len = 0;
  }
  if(n > SIZE_MAX || (size_t)n > p->limit - p->len) return wc_limit;
 }
 p->left = n;
 p->offset = 0;
 p->active = true;
 return wc_ok;
}
webcurl_result ws_feed_mutable(webcurl_ws *p, uint8_t *data, size_t length, size_t *used, webcurl_ws_event *event) {
 const webcurl_bytes in = web_bytes(data, length);
 *used = 0;
 *event = (webcurl_ws_event){};
 if(p->bad || p->closed) return wc_invalid;
 if(p->delivered) {
  p->len = 0;
  p->delivered = false;
 }
 for(;;) {
  if(!p->active) {
   while(p->header_len < p->header_need && *used < in.len) {
    p->header[p->header_len++] = in.data[(*used)++];
    if(p->header_len == 2) {
     unsigned n = p->header[1] & 127U;
     p->header_need = 2U + (n == 126 ? 2 : n == 127 ? 8 : 0) + ((p->header[1] & 128U) ? 4 : 0);
    }
   }
   if(p->header_len < p->header_need) return wc_more;
   webcurl_result r = begin(p);
   if(r != wc_ok) return fail(p, r);
  }
  size_t n = in.len - *used;
  if(p->left < n) n = (size_t)p->left;
  if(p->fin && !p->fragmented && !p->offset && (p->opcode == 1 || p->opcode == 2) && p->left == n) {
   uint8_t *payload = data + *used;
   if(p->masked && n) mask_copy(payload, payload, n, p->mask, 0);
   event->opcode = p->opcode;
   event->data = web_bytes(n ? payload : nullptr, n);
   if(p->opcode == 1 && !utf8_valid(event->data.data, event->data.len)) return fail(p, wc_invalid);
   *used += n;
   p->left = 0;
   p->active = false;
   p->header_len = 0;
   p->header_need = 2;
   return wc_message;
  }
  if(n) {
   if(p->opcode < 8) {
    webcurl_result r = reserve(p, (size_t)p->left);
    if(r != wc_ok) return fail(p, r);
   }
   uint8_t *dst = p->opcode >= 8 ? p->control + p->control_len : p->message + p->len;
   if(!p->masked) memcpy(dst, in.data + *used, n);
   else mask_copy(dst, in.data + *used, n, p->mask, (size_t)p->offset);
   if(p->opcode >= 8) p->control_len += n;
   else p->len += n;
   p->left -= n;
   p->offset += n;
   *used += n;
  }
  if(p->left) return wc_more;
  p->active = false;
  p->header_len = 0;
  p->header_need = 2;
  if(p->opcode >= 8) {
   event->opcode = p->opcode;
   event->data = web_bytes(p->control, p->control_len);
   if(p->opcode == 8) {
    if(!close_payload(event->data)) return fail(p, wc_invalid);
    p->closed = true;
    return wc_close;
   }
   return p->opcode == 9 ? wc_ping : wc_pong;
  }
  p->fragmented = !p->fin;
  if(p->fin) {
   event->opcode = p->message_opcode;
   event->data = web_bytes(p->message, p->len);
   if(event->opcode == 1 && !utf8_valid(event->data.data, event->data.len)) return fail(p, wc_invalid);
   p->delivered = true;
   return wc_message;
  }
  if(*used == in.len) return wc_more;
 }
}
webcurl_result webcurl_ws_frame(webcurl_ws_role role, uint8_t opcode, webcurl_bytes data, uint8_t *out, size_t cap, size_t *written) {
 *written = 0;
 if(!opcode || !opcode_ok(opcode) || (opcode >= 8 && data.len > 125) || (opcode == 8 && !close_payload(data)) || (opcode == 1 && !utf8_valid(data.data, data.len)))
  return wc_invalid;
 uint64_t len = data.len;
 if(len > INT64_MAX) return wc_limit;
 bool masked = role == wc_ws_client;
 size_t head = 2U + (len < 126 ? 0 : len <= 65535 ? 2 : 8) + (masked ? 4 : 0);
 if(head > cap || data.len > cap - head) return wc_limit;
 uint8_t mask[4] = {};
 if(masked && RAND_bytes(mask, 4) != 1) return wc_io_error;
 out[0] = (uint8_t)(128U | opcode);
 out[1] = (uint8_t)((masked ? 128 : 0) | (len < 126 ? len : len <= 65535 ? 126 : 127));
 size_t pos = 2;
 if(len >= 126 && len <= 65535) {
  write_be16(out + pos, (uint16_t)len);
  pos += 2;
 } else if(len > 65535)
  for(unsigned i = 8; i > 0; --i) out[pos++] = (uint8_t)(len >> ((i - 1U) * 8U));
 if(masked) {
  memcpy(out + pos, mask, 4);
  pos += 4;
 }
 if(masked && data.len) mask_copy(out + pos, data.data, data.len, mask, 0);
 else if(data.len) memcpy(out + pos, data.data, data.len);
 *written = pos + data.len;
 return wc_ok;
}
bool ws_client_key(char out[25]) {
 uint8_t raw[16];
 if(RAND_bytes(raw, sizeof(raw)) != 1) return false;
 return EVP_EncodeBlock((unsigned char *)out, raw, sizeof(raw)) == 24;
}
static bool webcurl_ws_accept(webcurl_bytes key, char out[29]) {
 if(key.len != 24 || key.data[22] != '=' || key.data[23] != '=') return false;
 uint8_t raw[18], canonical[25], digest[EVP_MAX_MD_SIZE], input[60];
 unsigned n = 0;
 if(EVP_DecodeBlock(raw, key.data, 24) != 18 || EVP_EncodeBlock(canonical, raw, 16) != 24 || memcmp(canonical, key.data, 24)) return false;
 memcpy(input, key.data, 24);
 memcpy(input + 24, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", 36);
 if(EVP_Digest(input, sizeof(input), digest, &n, EVP_sha1(), nullptr) != 1 || n != 20) return false;
 return EVP_EncodeBlock((unsigned char *)out, digest, 20) == 28;
}
static bool one(const webcurl_http_head *h, const char *name, webcurl_bytes *v) { return webcurl_http_find(h, name, v) == 1; }
static bool has_field_token(const webcurl_http_head *h, const char *name, const char *token) {
 for(size_t i = 0; i < h->field_count; ++i)
  if(web_ci(h->fields[i].name, name) && http_has_token(h->fields[i].value, token)) return true;
 return false;
}
static bool upgrade(const webcurl_http_head *h) {
 webcurl_bytes v;
 return h && h->minor_version == 1 && !h->chunked && !h->has_length &&
        (h->request ? has_field_token(h, "upgrade", "websocket") : one(h, "Upgrade", &v) && http_has_token(v, "websocket")) && has_field_token(h, "connection", "upgrade");
}
bool ws_server_handshake(const webcurl_http_head *h, char accept[29]) {
 webcurl_bytes v;
 return upgrade(h) && h->request && web_equal(h->method, web_literal("GET")) && one(h, "Host", &v) && v.len && one(h, "Sec-WebSocket-Version", &v) &&
        web_equal(v, web_literal("13")) && one(h, "Sec-WebSocket-Key", &v) && webcurl_ws_accept(v, accept);
}
bool ws_client_handshake(const webcurl_http_head *h, webcurl_bytes key) {
 char expected[29];
 webcurl_bytes v;
 return upgrade(h) && !h->request && h->status == 101 && webcurl_ws_accept(key, expected) && one(h, "Sec-WebSocket-Accept", &v) && v.len == 28 && !memcmp(v.data, expected, 28) &&
        !webcurl_http_find(h, "Sec-WebSocket-Extensions", nullptr) && webcurl_http_find(h, "Sec-WebSocket-Protocol", nullptr) == 0;
}
