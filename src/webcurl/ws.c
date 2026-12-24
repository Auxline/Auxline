// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "crypto.h"
#include "grow.h"
#include "webcurl.h"
wslink *wsopen(webconn *c) {
 wslink *l = malloc(sizeof(*l));
 if(l) {
  *l = (wslink){.stream = c->stream, .client = !c->server, .in = c->buf, .incap = c->cap, .pos = c->pos, .len = c->len};
  c->stream = nullptr;
  c->buf = nullptr;
 }
 httpfree(c);
 return l;
}
void wsfree(wslink *l) {
 if(!l) return;
 streamfree(l->stream);
 free(l->in);
 free(l->out);
 free(l);
}
static void mask(uint8_t *data, size_t n) {
 const uint8_t *key = data - 4;
 for(size_t i = 0; i < n; ++i) data[i] ^= key[i & 3];
}
bool wsput(wslink *l, uint8_t opcode, const void *data, size_t n) {
 if(l->closing) return true;
 const size_t wide = n < 126 ? 0 : n < 65536 ? 2 : 8, need = 2 + wide + (l->client ? 4 : 0) + n;
 if(l->tail + need > l->outcap) {
  l->tail -= l->head;
  memmove(l->out, l->out + l->head, l->tail);
  l->head = 0;
  uint8_t *out = growarray(l->out, &l->outcap, l->tail + need, 512, 1);
  if(!out) return false;
  l->out = out;
 }
 uint8_t *p = l->out + l->tail;
 l->tail += need;
 *p++ = 128 | opcode;
 *p++ = (uint8_t)((l->client ? 128 : 0) | (wide == 8 ? 127 : wide ? 126 : n));
 for(size_t i = wide; i; --i) *p++ = (uint8_t)(n >> (i - 1) * 8);
 if(l->client) {
  randbytes(p, 4);
  p += 4;
 }
 memcpy(p, data, n);
 if(l->client) mask(p, n);
 l->closing = opcode == 8;
 return true;
}
webrc wsflush(wslink *l) {
 while(l->head < l->tail) {
  size_t n;
  const webrc r = streamwrite(l->stream, l->out + l->head, l->tail - l->head, &n);
  if(r != wcok) return r;
  l->head += n;
 }
 free(l->out);
 l->out = nullptr;
 l->head = l->tail = l->outcap = 0;
 return wcok;
}
webrc wsread(wslink *l, uint8_t *opcode, strview *data) {
 for(;;) {
  uint8_t *h = l->in + l->pos;
  const size_t have = l->len - l->pos;
  size_t need = 2;
  if(have >= 2) {
   const size_t size = h[1] & 127, wide = size == 126 ? 2 : size == 127 ? 8 : 0, key = h[1] & 128 ? 4 : 0;
   need += wide + key;
   if(have >= need) {
    const size_t n = wide ? readbe(h + 2, wide) : size;
    if(have - need >= n) {
     uint8_t *p = h + need;
     if(key) mask(p, n);
     l->pos += need + n;
     *opcode = *h & 15;
     *data = (strview){(const char *)p, n};
     if(*opcode == 8) {
      wsput(l, 8, p, n);
      return wcclose;
     }
     if(*opcode == 10) return wcpong;
     if(*opcode == 9) {
      wsput(l, 10, p, n);
      continue;
     }
     if(*opcode) l->opcode = *opcode;
     *opcode = l->opcode;
     if(l->msg || *h < 128) {
      const bool end = *h >= 128;
      memmove(l->in + l->msg, p, n);
      l->msg += n;
      if(!end) continue;
      *data = (strview){(const char *)l->in, l->msg};
      l->msg = 0;
     }
     return wcmessage;
    }
    need += n;
   }
  }
  memmove(l->in + l->msg, h, have);
  l->pos = l->msg;
  l->len = l->msg + have;
  if(l->pos + need > l->incap) {
   uint8_t *in = growarray(l->in, &l->incap, l->pos + need, 1024, 1);
   if(!in) return wcnomem;
   l->in = in;
  }
  size_t n;
  const webrc r = streamread(l->stream, l->in + l->len, l->incap - l->len, &n);
  if(r != wcok) {
   if(!l->len) {
    free(l->in);
    l->in = nullptr;
    l->incap = 0;
   }
   return r;
  }
  l->len += n;
 }
}
