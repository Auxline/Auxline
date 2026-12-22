// SPDX-License-Identifier: Apache-2.0
#include "webcurl.h"
#include <string.h>
enum { literal = 64, over = 128, wordbits = 10, offsetbits = 8, sizebits = 7 };
enum { magic, header, block, plain, sizes, lengths, symbols, ended };
static uint32_t entry(unsigned kind, unsigned s, unsigned bits) {
 unsigned more = 0;
 if(kind == wordbits && s > 255) {
  s -= 257;
  if(s > 28) return s + 1 ? 0 : over | bits << 8 | bits;
  if(s == 28) s = 258;
  else {
   if(s > 7) {
    more = (s >> 2) - 1;
    s = (4 + (s & 3)) << more;
   }
   s += 3;
  }
 } else if(kind == offsetbits) {
  if(s > 29) return 0;
  if(s > 3) {
   more = (s >> 1) - 1;
   s = (2 + (s & 1)) << more;
  }
  ++s;
 } else bits |= literal;
 return s << 16 | (bits & 15) << 8 | (bits + more);
}
static void build(codes *c, uint32_t *fast, unsigned kind, const uint8_t *size, unsigned n) {
 unsigned count[16] = {}, next[17] = {}, code = 0, done = 0;
 for(unsigned i = 0; i < n; ++i) ++count[size[i]];
 count[0] = 0;
 for(unsigned i = 1; i < 16; ++i) {
  c->first[i] = (int)next[i] - (int)code;
  code += count[i];
  c->limit[i] = code << (16 - i);
  next[i + 1] = next[i] + count[i];
  code <<= 1;
 }
 if(c->limit[kind] != 65536) memset(fast, 0, sizeof(*fast) << kind);
 for(unsigned i = 0; i < n; ++i)
  if(size[i]) c->sorted[next[size[i]]++] = (uint16_t)i;
 code = 0;
 for(unsigned bits = 1; bits <= kind; ++bits) {
  for(unsigned k = count[bits]; k; --k) {
   fast[code] = entry(kind, c->sorted[done++], bits);
   const unsigned flip = ~code & ((1U << bits) - 1);
   if(!flip) break;
   const unsigned top = 1U << (31 - __builtin_clz(flip));
   code = (code & (top - 1)) | top;
  }
  if(bits < kind) memcpy(fast + (1U << bits), fast, sizeof(*fast) << bits);
 }
}
[[gnu::noinline]] static uint32_t slow(const codes *c, unsigned kind, uint64_t bits) {
 const unsigned code = __builtin_bitreverse16((uint16_t)bits);
 for(unsigned i = 1; i < 16; ++i)
  if(code < c->limit[i]) return entry(kind, c->sorted[(int)(code >> (16 - i)) + c->first[i]], i);
 return 0;
}
static inline unsigned extra(uint32_t e, uint64_t bits) { return (e >> 16) + (unsigned)((bits & ((1ULL << (e & 63)) - 1)) >> (e >> 8 & 15)); }
webrc unzip(zip *z, strview part, httpreply *r) {
 const uint8_t *in = (const uint8_t *)part.data, *end = in + part.size;
 uint64_t bits = z->bits;
 unsigned n = z->n;
 webrc rc = wcbody;
#define fill() \
 if(end - in >= 8) { \
  uint64_t word; \
  memcpy(&word, in, 8); \
  bits |= word << n; \
  in += (63 - n) >> 3; \
  n |= 56; \
 } else \
  for(; n < 56 && in < end; n += 8) bits |= (uint64_t)*in++ << n
#define need(want) \
 if(n < (want)) goto done
#define take(count) (bits >>= (count), n -= (count))
 for(;;) {
  fill();
  switch(z->stage) {
  case magic:
   need(32);
   z->flags = (uint8_t)(bits >> 24);
   z->left = 6;
   take(32);
   z->stage = header;
   break;
  case header:
   if(z->left) {
    need(8);
    --z->left;
    take(8);
   } else if(z->flags & 4) {
    need(16);
    z->left = bits & 65535;
    z->flags ^= 4;
    take(16);
   } else if(z->flags & 24) {
    need(8);
    if(!(bits & 255)) z->flags ^= z->flags & 8 ? 8 : 16;
    take(8);
   } else {
    if(z->flags & 2) {
     need(16);
     take(16);
    }
    z->stage = block;
   }
   break;
  case block: {
   if(z->last) {
    z->stage = ended;
    break;
   }
   need(3);
   const unsigned kind = bits >> 1 & 3;
   z->last = bits & 1;
   z->left = 0;
   take(3);
   if(kind == 3) goto bad;
   z->stage = (uint8_t[]){plain, symbols, sizes}[kind];
   if(kind == 1) {
    for(unsigned i = 0; i < 320; ++i) z->size[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : i < 288 ? 8 : 5;
    build(&z->words, z->fastwords, wordbits, z->size, 288);
    build(&z->offsets, z->fastoffsets, offsetbits, z->size + 288, 32);
   } else if(!kind) {
    const unsigned odd = n & 7;
    take(odd);
   }
   break;
  }
  case plain:
   if(!z->left) {
    need(32);
    z->left = (bits & 65535) + 1;
    take(32);
   }
   if(!replyroom(r, z->left)) goto full;
   for(; z->left > 1 && n; --z->left) {
    r->data[r->size++] = (uint8_t)bits;
    take(8);
   }
   if(z->left > 1) {
    const size_t rest = (size_t)(end - in), some = z->left - 1 < rest ? z->left - 1 : rest;
    memcpy(r->data + r->size, in, some);
    bits = 0;
    r->size += some;
    in += some;
    z->left -= (unsigned)some;
    if(z->left > 1) goto done;
   }
   z->stage = block;
   break;
  case sizes:
   if(!z->left) {
    need(14);
    z->nwords = (uint16_t)((bits & 31) + 257);
    z->total = (uint16_t)(z->nwords + (bits >> 5 & 31) + 1);
    z->left = (unsigned)(bits >> 10 & 15) + 4;
    z->at = 0;
    memset(z->size, 0, 19);
    take(14);
   }
   for(; z->at < z->left; ++z->at) {
    fill();
    need(3);
    z->size[(const uint8_t[]){16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15}[z->at]] = bits & 7;
    take(3);
   }
   build(&z->offsets, z->fastoffsets, sizebits, z->size, 19);
   z->at = 0;
   z->stage = lengths;
   break;
  case lengths:
   while(z->at < z->total) {
    fill();
    const uint32_t e = z->fastoffsets[bits & ((1 << sizebits) - 1)];
    const unsigned used = e & 15, size = e >> 16;
    if(!e || used > n) {
     need(14);
     goto bad;
    }
    if(size < 16) {
     z->size[z->at++] = (uint8_t)size;
     take(used);
     continue;
    }
    const unsigned more = size == 16 ? 2 : size == 17 ? 3 : 7, count = (size == 18 ? 11 : 3) + (unsigned)(bits >> used & ((1U << more) - 1));
    need(used + more);
    if(z->at + count > z->total || (size == 16 && !z->at)) goto bad;
    memset(z->size + z->at, size == 16 ? z->size[z->at - 1] : 0, count);
    z->at += count;
    take(used + more);
   }
   build(&z->words, z->fastwords, wordbits, z->size, z->nwords);
   build(&z->offsets, z->fastoffsets, offsetbits, z->size + z->nwords, z->total - z->nwords);
   z->stage = symbols;
   break;
  case symbols: {
   uint8_t *to = r->data + r->size, *most = r->data + r->cap;
   for(;;) {
    if(most - to < 300) {
     r->size = (size_t)(to - r->data);
     if(!replyroom(r, 16384)) goto full;
     to = r->data + r->size;
     most = r->data + r->cap;
    }
    fill();
    uint32_t e = z->fastwords[bits & ((1 << wordbits) - 1)];
    if(e & literal && n >= 30) {
     *to++ = (uint8_t)(e >> 16);
     take(e & 15);
     e = z->fastwords[bits & ((1 << wordbits) - 1)];
     if(e & literal) {
      *to++ = (uint8_t)(e >> 16);
      take(e & 15);
      e = z->fastwords[bits & ((1 << wordbits) - 1)];
      if(e & literal) {
       *to++ = (uint8_t)(e >> 16);
       take(e & 15);
       continue;
      }
     }
     fill();
    }
    if(!e) e = slow(&z->words, wordbits, bits);
    const unsigned used = e & (e & literal ? 15 : 63);
    r->size = (size_t)(to - r->data);
    if(!e || used > n) {
     need(20);
     goto bad;
    }
    if(e & literal) {
     *to++ = (uint8_t)(e >> 16);
     take(used);
     continue;
    }
    if(e & over) {
     take(e & 15);
     z->stage = block;
     break;
    }
    const uint64_t rest = bits >> used;
    uint32_t o = z->fastoffsets[rest & ((1 << offsetbits) - 1)];
    if(!o) o = slow(&z->offsets, offsetbits, rest);
    const unsigned both = used + (o & 63);
    if(!o || both > n) {
     need(48);
     goto bad;
    }
    size_t back = extra(o, rest);
    uint8_t *stop = to + extra(e, bits);
    take(both);
    if(back > r->size) goto bad;
    const uint8_t *from = to - back;
    for(; back < 16 && to < stop; back *= 2) {
     uint8_t some[16];
     memcpy(some, from, 16);
     memcpy(to, some, 16);
     to += back;
    }
    for(; to < stop; to += 16, from += 16) memcpy(to, from, 16);
    to = stop;
   }
   break;
  }
  default: goto done;
  }
 }
bad:
 rc = wcinvalid;
 goto done;
full:
 rc = wcnomem;
done:
 z->bits = bits;
 z->n = n;
 return rc;
}
