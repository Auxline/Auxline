// SPDX-License-Identifier: Apache-2.0
#include "net/net.h"
enum { literal= 64, over= 128, wordbits= 10, offbits= 8 };
enum { magic, header, block, plain, sizes, lengths, symbols, ended };
static u32 entry(unsigned kind, unsigned s, unsigned bits) {
 unsigned more= 0;
 if(kind == wordbits && s > 255) {
  s-= 257;
  if(s > 28) return over | bits << 8 | bits;
  if(s == 28) s= 258;
  else {
   if(s > 7) {
    more= (s >> 2) - 1;
    s= (4 + (s & 3)) << more;
   }
   s+= 3;
  }
 } else if(kind == offbits) {
  if(s > 3) {
   more= (s >> 1) - 1;
   s= (2 + (s & 1)) << more;
  }
  ++s;
 } else bits|= literal;
 return s << 16 | (bits & 15) << 8 | (bits + more);
}
static void build(codes *c, u32 *fast, unsigned kind, const u8 *size, unsigned n) {
 unsigned count[16]= {}, next[17]= {}, code= 0, done= 0;
 for(unsigned i= 0; i < n; ++i) ++count[size[i]];
 count[0]= 0;
 for(unsigned i= 1; i < 16; ++i) {
  c->first[i]= (int)next[i] - (int)code;
  code+= count[i];
  c->limit[i]= code << (16 - i);
  next[i + 1]= next[i] + count[i];
  code<<= 1;
 }
 if(c->limit[kind] != 65536) memset(fast, 0, sizeof(*fast) << kind);
 for(unsigned i= 0; i < n; ++i)
  if(size[i]) c->sorted[next[size[i]]++]= (u16)i;
 code= 0;
 for(unsigned bits= 1; bits <= kind; ++bits) {
  for(unsigned k= count[bits]; k; --k) {
   fast[code]= entry(kind, c->sorted[done++], bits);
   const unsigned flip= ~code & ((1U << bits) - 1);
   if(!flip) break;
   const unsigned top= 1U << (31 - clz(flip));
   code= (code & (top - 1)) | top;
  }
  if(bits < kind) memcpy(fast + (1U << bits), fast, sizeof(*fast) << bits);
 }
}
[[gnu::noinline]] static u32 slow(const codes *c, unsigned kind, u64 bits) {
 const unsigned code= __builtin_bitreverse16((u16)bits);
 for(unsigned i= 1; i < 16; ++i)
  if(code < c->limit[i]) return entry(kind, c->sorted[(int)(code >> (16 - i)) + c->first[i]], i);
 return 0;
}
static inline unsigned extra(u32 e, u64 bits) { return (e >> 16) + (unsigned)((bits & ((1ULL << (e & 63)) - 1)) >> (e >> 8 & 15)); }
void unzip(zip *z, strview part, httpreply *r) {
 const u8 *in= (const u8 *)part.data, *end= in + part.size;
 u64 bits= z->bits;
 unsigned n= z->n;
#define fill() \
 if(end - in >= 8) { \
  u64 word; \
  memcpy(&word, in, 8); \
  bits|= word << n; \
  in+= (63 - n) >> 3; \
  n|= 56; \
 } else \
  for(; n < 56 && in < end; n+= 8) bits|= (u64) * in++ << n
#define need(want) \
 if(n < (want)) goto done
#define take(count) (bits>>= (count), n-= (count))
 for(;;) {
  fill();
  switch(z->stage) {
  case magic:
   need(32);
   take(32);
   z->stage= header;
   break;
  case header:
   need(48);
   take(48);
   z->stage= block;
   break;
  case block: {
   if(z->last) {
    z->stage= ended;
    break;
   }
   need(3);
   const unsigned kind= bits >> 1 & 3;
   z->last= bits & 1;
   z->left= 0;
   take(3);
   z->stage= (u8[]){plain, symbols, sizes}[kind];
   if(kind == 1) {
    for(unsigned i= 0; i < 320; ++i) z->size[i]= i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : i < 288 ? 8 : 5;
    build(&z->words, z->fastwords, wordbits, z->size, 288);
    build(&z->offsets, z->fastoff, offbits, z->size + 288, 32);
   } else if(!kind) {
    const unsigned odd= n & 7;
    take(odd);
   }
   break;
  }
  case plain:
   if(!z->left) {
    need(32);
    z->left= (bits & 65535) + 1;
    take(32);
   }
   replyroom(r, z->left);
   for(; z->left > 1 && n; --z->left) {
    r->data[r->size++]= (u8)bits;
    take(8);
   }
   if(z->left > 1) {
    const uz rest= (uz)(end - in), some= z->left - 1 < rest ? z->left - 1 : rest;
    memcpy(r->data + r->size, in, some);
    bits= 0;
    r->size+= some;
    in+= some;
    z->left-= (unsigned)some;
    if(z->left > 1) goto done;
   }
   z->stage= block;
   break;
  case sizes:
   if(!z->left) {
    need(14);
    z->nwords= (u16)((bits & 31) + 257);
    z->total= (u16)(z->nwords + (bits >> 5 & 31) + 1);
    z->left= (unsigned)(bits >> 10 & 15) + 4;
    z->at= 0;
    memset(z->size, 0, 19);
    take(14);
   }
   for(; z->at < z->left; ++z->at) {
    fill();
    need(3);
    z->size[(const u8[]){16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15}[z->at]]= bits & 7;
    take(3);
   }
   build(&z->offsets, z->fastoff, 7, z->size, 19);
   z->at= 0;
   z->stage= lengths;
   break;
  case lengths:
   while(z->at < z->total) {
    fill();
    const u32 e= z->fastoff[bits & 127];
    const unsigned used= e & 15, size= e >> 16;
    if(!e || used > n) goto done;
    if(size < 16) {
     z->size[z->at++]= (u8)size;
     take(used);
     continue;
    }
    const unsigned more= size == 16 ? 2 : size == 17 ? 3 : 7, count= (size == 18 ? 11 : 3) + (unsigned)(bits >> used & ((1U << more) - 1));
    need(used + more);
    memset(z->size + z->at, size == 16 ? z->size[z->at - 1] : 0, count);
    z->at+= count;
    take(used + more);
   }
   build(&z->words, z->fastwords, wordbits, z->size, z->nwords);
   build(&z->offsets, z->fastoff, offbits, z->size + z->nwords, z->total - z->nwords);
   z->stage= symbols;
   break;
  case symbols: {
   u8 *to= r->data + r->size, *most= r->data + r->cap;
   for(;;) {
    if(most - to < 300) {
     r->size= (uz)(to - r->data);
     replyroom(r, 16384);
     to= r->data + r->size;
     most= r->data + r->cap;
    }
    fill();
    u32 e= z->fastwords[bits & ((1 << wordbits) - 1)];
    if(e & literal && n >= 30) {
     *to++= (u8)(e >> 16);
     take(e & 15);
     e= z->fastwords[bits & ((1 << wordbits) - 1)];
     if(e & literal) {
      *to++= (u8)(e >> 16);
      take(e & 15);
      e= z->fastwords[bits & ((1 << wordbits) - 1)];
      if(e & literal) {
       *to++= (u8)(e >> 16);
       take(e & 15);
       continue;
      }
     }
     fill();
    }
    if(!e) e= slow(&z->words, wordbits, bits);
    const unsigned used= e & (e & literal ? 15 : 63);
    r->size= (uz)(to - r->data);
    if(!e || used > n) goto done;
    if(e & literal) {
     *to++= (u8)(e >> 16);
     take(used);
     continue;
    }
    if(e & over) {
     take(e & 15);
     z->stage= block;
     break;
    }
    const u64 rest= bits >> used;
    u32 o= z->fastoff[rest & ((1 << offbits) - 1)];
    if(!o) o= slow(&z->offsets, offbits, rest);
    const unsigned both= used + (o & 63);
    if(!o || both > n) goto done;
    uz back= extra(o, rest);
    u8 *stop= to + extra(e, bits);
    take(both);
    const u8 *from= to - back;
    for(; back < 16 && to < stop; back*= 2) {
     u8 some[16];
     memcpy(some, from, 16);
     memcpy(to, some, 16);
     to+= back;
    }
    for(; to < stop; to+= 16, from+= 16) memcpy(to, from, 16);
    to= stop;
   }
   break;
  }
  default: goto done;
  }
 }
done:
 z->bits= bits;
 z->n= n;
}
