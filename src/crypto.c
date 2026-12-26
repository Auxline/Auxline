// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "crypto.h"
#include <sys/random.h>
#ifdef __x86_64__
#include <immintrin.h>
#else
#include <arm_neon.h>
#endif
void randbytes(void *out, size_t n) {
 uint8_t *p = out;
 while(n) {
  const ssize_t got = getrandom(p, n, 0);
  if(got > 0) p += got, n -= (size_t)got;
 }
}
static uint32_t rotr(uint32_t x, int n) { return x >> n | x << (32 - n); }
static uint32_t rotl(uint32_t x, int n) { return x << n | x >> (32 - n); }
static void shablock(uint32_t h[8], const uint8_t *p) {
 static const uint32_t k[64] = {0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
                                0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
                                0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
                                0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
                                0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
                                0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
 uint32_t w[64], a, b, c, d, e, f, g, hh;
 for(int i = 0; i < 16; ++i) w[i] = readbe32(p + 4 * i);
 for(int i = 16; i < 64; ++i) {
  const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ w[i - 15] >> 3, s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ w[i - 2] >> 10;
  w[i] = w[i - 16] + s0 + w[i - 7] + s1;
 }
 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
 for(int i = 0; i < 64; ++i) {
  const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25), ch = (e & f) ^ (~e & g), t1 = hh + s1 + ch + k[i] + w[i];
  const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22), maj = (a & b) ^ (a & c) ^ (b & c), t2 = s0 + maj;
  hh = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
 }
 h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += hh;
}
void shainit(shactx *c) { *c = (shactx){{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}, 0, {}}; }
void shaadd(shactx *c, const void *data, size_t n) {
 const uint8_t *p = data;
 size_t at = c->len & 63;
 c->len += n;
 if(at) {
  const size_t take = n < 64 - at ? n : 64 - at;
  memcpy(c->buf + at, p, take);
  p += take, n -= take, at += take;
  if(at == 64) shablock(c->h, c->buf);
  else return;
 }
 while(n >= 64) shablock(c->h, p), p += 64, n -= 64;
 memcpy(c->buf, p, n);
}
void shaend(shactx *c, uint8_t out[32]) {
 const uint64_t bits = c->len * 8;
 size_t at = c->len & 63;
 c->buf[at++] = 0x80;
 if(at > 56) {
  memset(c->buf + at, 0, 64 - at);
  shablock(c->h, c->buf);
  at = 0;
 }
 memset(c->buf + at, 0, 56 - at);
 for(int i = 0; i < 8; ++i) c->buf[56 + i] = (uint8_t)(bits >> (7 - i) * 8);
 shablock(c->h, c->buf);
 for(int i = 0; i < 8; ++i) writebe32(out + 4 * i, c->h[i]);
}
void sha256(uint8_t out[32], const void *data, size_t n) {
 shactx c;
 shainit(&c);
 shaadd(&c, data, n);
 shaend(&c, out);
}
void sha1(uint8_t out[20], const void *a, size_t an, const void *b, size_t bn) {
 uint32_t h[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
 uint8_t buf[128];
 const size_t total = an + bn;
 memcpy(buf, a, an);
 memcpy(buf + an, b, bn);
 size_t at = total;
 buf[at++] = 0x80;
 if(at > 56) {
  memset(buf + at, 0, 120 - at);
  at = 120;
 } else memset(buf + at, 0, 56 - at), at = 56;
 for(int i = 0; i < 8; ++i) buf[at + (size_t)i] = (uint8_t)(total * 8 >> (7 - i) * 8);
 for(size_t off = 0; off < at + 8; off += 64) {
  uint32_t w[80];
  for(int i = 0; i < 16; ++i) w[i] = readbe32(buf + off + 4 * i);
  for(int i = 16; i < 80; ++i) w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  uint32_t aa = h[0], bb = h[1], cc = h[2], dd = h[3], ee = h[4];
  for(int i = 0; i < 80; ++i) {
   const uint32_t f = i < 20 ? (bb & cc) | (~bb & dd) : i < 40 ? bb ^ cc ^ dd : i < 60 ? (bb & cc) | (bb & dd) | (cc & dd) : bb ^ cc ^ dd;
   const uint32_t k = i < 20 ? 0x5a827999 : i < 40 ? 0x6ed9eba1 : i < 60 ? 0x8f1bbcdc : 0xca62c1d6;
   const uint32_t t = rotl(aa, 5) + f + ee + k + w[i];
   ee = dd, dd = cc, cc = rotl(bb, 30), bb = aa, aa = t;
  }
  h[0] += aa, h[1] += bb, h[2] += cc, h[3] += dd, h[4] += ee;
 }
 for(int i = 0; i < 5; ++i) writebe32(out + 4 * i, h[i]);
}
void md5(uint8_t out[16], const void *data, size_t n) {
 static const uint32_t k[64] = {0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1,
                                0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453,
                                0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942,
                                0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
                                0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d,
                                0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
 static const uint8_t s[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                               4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
 uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
 uint8_t buf[128];
 memcpy(buf, data, n);
 size_t at = n;
 buf[at++] = 0x80;
 if(at > 56) memset(buf + at, 0, 64 - at), at = 64;
 else memset(buf + at, 0, 56 - at), at = 56;
 for(int i = 0; i < 8; ++i) buf[at + (size_t)i] = (uint8_t)(n * 8 >> i * 8);
 for(size_t off = 0; off < at + 8; off += 64) {
  uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
  for(int i = 0; i < 16; ++i)
   w[i] =
   (uint32_t)buf[off + 4 * (size_t)i] | (uint32_t)buf[off + 4 * (size_t)i + 1] << 8 | (uint32_t)buf[off + 4 * (size_t)i + 2] << 16 | (uint32_t)buf[off + 4 * (size_t)i + 3] << 24;
  for(int i = 0; i < 64; ++i) {
   const uint32_t f = i < 16 ? (b & c) | (~b & d) : i < 32 ? (d & b) | (~d & c) : i < 48 ? b ^ c ^ d : c ^ (b | ~d);
   const int g = i < 16 ? i : i < 32 ? (5 * i + 1) & 15 : i < 48 ? (3 * i + 5) & 15 : 7 * i & 15;
   const uint32_t t = d;
   d = c, c = b, b += rotl(a + f + k[i] + w[g], s[i]), a = t;
  }
  h[0] += a, h[1] += b, h[2] += c, h[3] += d;
 }
 for(int i = 0; i < 4; ++i) out[4 * i] = (uint8_t)h[i], out[4 * i + 1] = (uint8_t)(h[i] >> 8), out[4 * i + 2] = (uint8_t)(h[i] >> 16), out[4 * i + 3] = (uint8_t)(h[i] >> 24);
}
void hmac256(uint8_t out[32], const uint8_t key[32], const uint8_t *data, size_t n) {
 uint8_t pad[64] = {}, inner[32];
 memcpy(pad, key, 32);
 shactx c;
 shainit(&c);
 for(int i = 0; i < 64; ++i) pad[i] ^= 0x36;
 shaadd(&c, pad, 64);
 shaadd(&c, data, n);
 shaend(&c, inner);
 shainit(&c);
 for(int i = 0; i < 64; ++i) pad[i] ^= 0x36 ^ 0x5c;
 shaadd(&c, pad, 64);
 shaadd(&c, inner, 32);
 shaend(&c, out);
}
void hkdf(uint8_t *out, size_t n, const uint8_t secret[32], const uint8_t *info, size_t infolen) {
 uint8_t t[32], buf[512];
 size_t tlen = 0;
 for(uint8_t i = 1; n; ++i) {
  memcpy(buf, t, tlen);
  memcpy(buf + tlen, info, infolen);
  buf[tlen + infolen] = i;
  hmac256(t, secret, buf, tlen + infolen + 1);
  tlen = 32;
  const size_t take = n < 32 ? n : 32;
  memcpy(out, t, take);
  out += take, n -= take;
 }
}
void base64enc(uint8_t *out, const uint8_t *data, size_t n) {
 static const char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
 size_t at = 0;
 for(size_t i = 0; i < n; i += 3) {
  const size_t left = n - i;
  const uint32_t v = (uint32_t)data[i] << 16 | (left > 1 ? (uint32_t)data[i + 1] << 8 : 0) | (left > 2 ? data[i + 2] : 0);
  out[at++] = (uint8_t)table[v >> 18 & 63];
  out[at++] = (uint8_t)table[v >> 12 & 63];
  out[at++] = left > 1 ? (uint8_t)table[v >> 6 & 63] : (uint8_t)'=';
  out[at++] = left > 2 ? (uint8_t)table[v & 63] : (uint8_t)'=';
 }
 out[at] = 0;
}
void base64dec(uint8_t *out, size_t *outlen, const uint8_t *data, size_t n) {
 size_t at = 0;
 uint32_t v = 0;
 int bits = 0;
 for(size_t i = 0; i < n; ++i) {
  const uint8_t c = data[i];
  const int digit = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
  if(digit < 0) continue;
  v = v << 6 | (uint32_t)digit;
  bits += 6;
  if(bits >= 8) out[at++] = (uint8_t)(v >> (bits -= 8));
 }
 *outlen = at;
 out[at] = 0;
}
typedef uint32_t four [[gnu::vector_size(16)]];
#ifdef __x86_64__
static b16 aesround(b16 s, b16 key) { return (b16)_mm_aesenc_si128((__m128i)s, (__m128i)key); }
static b16 aeslast(b16 s, b16 key) { return (b16)_mm_aesenclast_si128((__m128i)s, (__m128i)key); }
static two clmul(two a, two b) { return (two)_mm_clmulepi64_si128((__m128i)a, (__m128i)b, 0); }
#else
static b16 aesround(b16 s, b16 key) { return vaesmcq_u8(vaeseq_u8(s, (b16){})) ^ key; }
static b16 aeslast(b16 s, b16 key) { return vaeseq_u8(s, (b16){}) ^ key; }
static two clmul(two a, two b) { return (two)vmull_p64(a[0], b[0]); }
#endif
static void aesinit(aead *a, const uint8_t *key, size_t size) {
 uint32_t w[60];
 const size_t step = size / 4;
 memcpy(w, key, size);
 for(size_t i = step, rcon = 1; i < 60; ++i) {
  uint32_t t = w[i - 1];
  if(!(i % step) || i % step == 4) {
   b16 s;
   memcpy(&s, (const uint32_t[4]){t, t, t, t}, 16);
   s = aeslast(s, (b16){});
   memcpy(&t, &s, 4);
  }
  if(!(i % step)) {
   t = rotr(t, 8) ^ (uint32_t)rcon;
   rcon = rcon << 1 ^ (rcon >> 7) * 0x11b;
  }
  w[i] = w[i - step] ^ t;
 }
 memcpy(a->rk, w, sizeof(w));
}
static four spot(const uint8_t *nonce) {
 four s = {0, 0, 0, 1U << 24};
 memcpy(&s, nonce, 12);
 return s;
}
static b16 aesone(const aead *a, b16 s) {
 s ^= a->rk[0];
 for(int i = 1; i < a->rounds; ++i) s = aesround(s, a->rk[i]);
 return aeslast(s, a->rk[a->rounds]);
}
static b16 back(b16 x) { return __builtin_shufflevector(x, x, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0); }
static two flip(two x) { return __builtin_shufflevector(x, x, 1, 0); }
static two fold(two low, two mid, two high) {
 const two c2 = {0xc200000000000000};
 low[1] ^= mid[0], high[0] ^= mid[1];
 for(int i = 0; i < 2; ++i) low = flip(low) ^ clmul(low, c2);
 return low ^ high;
}
static void ghash(const aead *a, const uint8_t *nonce, const uint8_t *ad, size_t adlen, const uint8_t *in, size_t n, uint8_t *tag) {
 two low = {}, mid = {}, high = {}, x = {};
 for(size_t blocks = (n + 15) / 16 + 1, left = blocks + !!adlen; left--;) {
  b16 m = {};
  if(!left) m = back((b16)(two){n * 8, adlen * 8});
  else if(left == blocks) memcpy(&m, ad, adlen);
  else if(left == 1 && n % 16) memcpy(&m, in, n % 16);
  else memcpy(&m, in, 16), in += 16;
  const two h = a->h[left % 4], p = (two)back(m) ^ x, q = flip(p);
  low ^= clmul(p, h), mid ^= clmul(q, h) ^ clmul(p, flip(h)), high ^= clmul(q, flip(h));
  x = (two){};
  if(left % 4) continue;
  x = fold(low, mid, high);
  low = mid = high = (two){};
 }
 const b16 s = back((b16)x) ^ aesone(a, (b16)spot(nonce));
 memcpy(tag, &s, 16);
}
static void aesctr(const aead *a, const uint8_t *nonce, const uint8_t *in, uint8_t *out, size_t n, size_t from) {
 four block = spot(nonce);
 for(size_t at = 2 + from / 16, skip = from % 16; n; at += 8, skip = 0) {
  b16 s[8], m;
  for(size_t i = 0; i < 8; ++i) block[3] = __builtin_bswap32((uint32_t)(at + i)), s[i] = (b16)block ^ a->rk[0];
  for(int j = 1; j < a->rounds; ++j)
   for(int i = 0; i < 8; ++i) s[i] = aesround(s[i], a->rk[j]);
  for(int i = 0; i < 8; ++i) s[i] = aeslast(s[i], a->rk[a->rounds]);
  const size_t take = n < 128 - skip ? n : 128 - skip;
  if(take < 128)
   for(size_t i = 0; i < take; ++i) out[i] = in[i] ^ ((const uint8_t *)s)[skip + i];
  else
   for(int i = 0; i < 8; ++i) memcpy(&m, in + 16 * i, 16), m ^= s[i], memcpy(out + 16 * i, &m, 16);
  in += take, out += take, n -= take;
 }
}
void aeadinit(aead *a, const uint8_t *key, size_t size, size_t tag) {
 *a = (aead){.rounds = (int)size / 4 + 6, .tag = tag};
 aesinit(a, key, size);
 const two h = (two)back(aesone(a, (b16){}));
 const uint64_t over = h[1] >> 63;
 a->h[0] = (two){h[0] << 1 ^ over, (h[1] << 1 | h[0] >> 63) ^ over * 0xc200000000000000};
 for(int i = 1; i < 4; ++i) {
  const two p = a->h[i - 1], q = a->h[0];
  a->h[i] = fold(clmul(p, q), clmul(flip(p), q) ^ clmul(p, flip(q)), clmul(flip(p), flip(q)));
 }
}
size_t aeadseal(const aead *a, uint8_t *out, const uint8_t *nonce, const uint8_t *in, size_t n, const uint8_t *ad, size_t adlen) {
 uint8_t tag[16];
 aesctr(a, nonce, in, out, n, 0);
 ghash(a, nonce, ad, adlen, out, n, tag);
 memcpy(out + n, tag, a->tag);
 return n + a->tag;
}
size_t aeadopen(const aead *a, uint8_t *out, const uint8_t *nonce, const uint8_t *in, size_t n) {
 aesctr(a, nonce, in, out, n - a->tag, 0);
 return n - a->tag;
}
void aeadpart(const aead *a, const uint8_t *nonce, uint8_t *data, size_t n, size_t from) { aesctr(a, nonce, data, data, n, from); }
typedef struct { uint64_t v[4]; } num;
static const num p256p = {{0xffffffffffffffff, 0xffffffff, 0, 0xffffffff00000001}}, p256n = {{0xf3b9cac2fc632551, 0xbce6faada7179e84, 0xffffffffffffffff, 0xffffffff00000000}};
static const num p256r2 = {{3, 0xfffffffbffffffff, 0xfffffffffffffffe, 0x4fffffffd}}, one = {{1}};
static num numload(const uint8_t *p) {
 num r;
 for(int i = 0; i < 4; ++i) memcpy(&r.v[i], p + 24 - 8 * i, 8), r.v[i] = __builtin_bswap64(r.v[i]);
 return r;
}
static void numstore(uint8_t *p, num a) {
 for(int i = 0; i < 4; ++i) a.v[i] = __builtin_bswap64(a.v[i]), memcpy(p + 24 - 8 * i, &a.v[i], 8);
}
[[gnu::always_inline]] static inline num trim(num a, uint64_t over, num mod) {
 num r;
 uint64_t low = 0;
 for(int i = 0; i < 4; ++i) r.v[i] = __builtin_subcl(a.v[i], mod.v[i], low, &low);
 for(int i = 0; i < 4; ++i) r.v[i] ^= (r.v[i] ^ a.v[i]) & -(uint64_t)(over < low);
 return r;
}
[[gnu::always_inline]] static inline num addmod(num a, num b, num mod) {
 num r;
 uint64_t over = 0;
 for(int i = 0; i < 4; ++i) r.v[i] = __builtin_addcl(a.v[i], b.v[i], over, &over);
 return trim(r, over, mod);
}
[[gnu::always_inline]] static inline num add(num a, num b) { return addmod(a, b, p256p); }
[[gnu::always_inline]] static inline num sub(num a, num b) {
 num r;
 uint64_t low = 0, over = 0;
 for(int i = 0; i < 4; ++i) r.v[i] = __builtin_subcl(a.v[i], b.v[i], low, &low);
 for(int i = 0; i < 4; ++i) r.v[i] = __builtin_addcl(r.v[i], p256p.v[i] & -low, over, &over);
 return r;
}
static uint64_t high(uint64_t a, uint64_t b) { return (uint64_t)((unsigned __int128)a * b >> 64); }
[[gnu::always_inline]] static inline num mul(num a, num b) {
 uint64_t t[6] = {}, c = 0;
 for(int i = 0; i < 4; ++i) {
  const uint64_t x = a.v[i];
  for(int j = 0; j < 4; ++j) t[j] = __builtin_addcl(t[j], x * b.v[j], c, &c);
  t[4] = __builtin_addcl(t[4], 0, c, &c), t[5] = c, c = 0;
  for(int j = 0; j < 4; ++j) t[j + 1] = __builtin_addcl(t[j + 1], high(x, b.v[j]), c, &c);
  t[5] += c, c = 0;
  const uint64_t q = t[0];
  t[0] = __builtin_addcl(t[1], q << 32, c, &c);
  t[1] = __builtin_addcl(t[2], q >> 32, c, &c);
  t[2] = __builtin_addcl(t[3], q * p256p.v[3], c, &c);
  t[3] = __builtin_addcl(t[4], high(q, p256p.v[3]), c, &c);
  t[4] = t[5] + c, c = 0;
 }
 return trim((num){{t[0], t[1], t[2], t[3]}}, t[4], p256p);
}
static num mulorder(num a, num b) {
 uint64_t t[5] = {};
 for(int i = 0; i < 4; ++i) {
  unsigned __int128 c = 0, d = 0;
  for(int j = 0; j < 4; ++j) c += (unsigned __int128)a.v[i] * b.v[j] + t[j], t[j] = (uint64_t)c, c >>= 64;
  c += t[4];
  const uint64_t q = t[0] * 0xccd1c8aaee00bc4f;
  for(int j = 0; j < 4; ++j) d += (unsigned __int128)q * p256n.v[j] + t[j], t[j ? j - 1 : 0] = (uint64_t)d, d >>= 64;
  c += d;
  t[3] = (uint64_t)c, t[4] = (uint64_t)(c >> 64);
 }
 num r;
 memcpy(&r, t, 32);
 return trim(r, t[4], p256n);
}
static num invert(num a, num mod, num times(num, num)) {
 num r = a;
 mod.v[0] -= 2;
 for(int i = 254; i >= 0; --i) {
  r = times(r, r);
  if(mod.v[i / 64] >> i % 64 & 1) r = times(r, a);
 }
 return r;
}
typedef struct { num x, y, z; } point;
static point pointdbl(point p) {
 const num delta = mul(p.z, p.z), gamma = mul(p.y, p.y), beta = mul(p.x, gamma), half = mul(sub(p.x, delta), add(p.x, delta));
 const num alpha = add(add(half, half), half), twice = add(beta, beta), quad = add(twice, twice), yz = add(p.y, p.z), g2 = mul(gamma, gamma), g4 = add(g2, g2), g8 = add(g4, g4);
 const num x = sub(mul(alpha, alpha), add(quad, quad));
 return (point){x, sub(mul(alpha, sub(quad, x)), add(g8, g8)), sub(sub(mul(yz, yz), gamma), delta)};
}
static point pointadd(point p, point q) {
 if(!(p.z.v[0] | p.z.v[1] | p.z.v[2] | p.z.v[3])) return q;
 const num zz = mul(p.z, p.z), ww = mul(q.z, q.z), u = mul(p.x, ww), s = mul(mul(p.y, q.z), ww), h = sub(mul(q.x, zz), u), r = sub(mul(mul(q.y, p.z), zz), s);
 const num hh = mul(h, h), hhh = mul(hh, h), v = mul(u, hh), x = sub(sub(mul(r, r), hhh), add(v, v));
 return (point){x, sub(mul(r, sub(v, x)), mul(s, hhh)), mul(mul(p.z, q.z), h)};
}
static void pointout(uint8_t out[65], point p) {
 const num z = invert(p.z, p256p, mul), zz = mul(z, z);
 out[0] = 4;
 numstore(out + 1, mul(mul(p.x, zz), one));
 numstore(out + 33, mul(mul(mul(p.y, zz), z), one));
}
static void pointbase(uint8_t out[65], const uint8_t scalar[32]) {
 static const point g[4] = {{{{0x79e730d418a9143c, 0x75ba95fc5fedb601, 0x79fb732b77622510, 0x18905f76a53755c6}},
                             {{0xddf25357ce95560a, 0x8b4ab8e4ba19e45c, 0xd2e88688dd21f325, 0x8571ff1825885d85}},
                             {{1, 0xffffffff00000000, 0xffffffffffffffff, 0xfffffffe}}},
                            {{{0x4f922fc516a0d2bb, 0xd5cc16c1a623499, 0x9241cf3a57c62c8b, 0x2f5e6961fd1b667f}},
                             {{0x5c15c70bf5a01797, 0x3d20b44d60956192, 0x4911b37071fdb52, 0xf648f9168d6f0f7b}},
                             {{1, 0xffffffff00000000, 0xffffffffffffffff, 0xfffffffe}}},
                            {{{0x62a8c244bfe20925, 0x91c19ac38fdce867, 0x5a96a5d5dd387063, 0x61d587d421d324f6}},
                             {{0xe87673a2a37173ea, 0x2384800853778b65, 0x10f8441e05bab43e, 0xfa11fe124621efbe}},
                             {{1, 0xffffffff00000000, 0xffffffffffffffff, 0xfffffffe}}},
                            {{{0x56f8410ef4f8b16a, 0x97241afec47b266a, 0xa406b8e6d9c87c1, 0x803f3e02cd42ab1b}},
                             {{0x7f0309a804dbec69, 0xa83b85f73bbad05f, 0xc6097273ad8e197f, 0xc097440e5067adc1}},
                             {{1, 0xffffffff00000000, 0xffffffffffffffff, 0xfffffffe}}}};
 point t[16], r = {};
 for(int i = 1; i < 16; ++i) t[i] = i & (i - 1) ? pointadd(t[i & (i - 1)], t[i & -i]) : g[__builtin_ctz((unsigned)i)];
 const num k = numload(scalar);
 for(int i = 63; i >= 0; --i) {
  r = pointdbl(r);
  const uint64_t d = (k.v[0] >> i & 1) | (k.v[1] >> i & 1) << 1 | (k.v[2] >> i & 1) << 2 | (k.v[3] >> i & 1) << 3;
  if(d) r = pointadd(r, t[d]);
 }
 pointout(out, r);
}
static void p256pub(p256key *key) {
 pointbase(key->pub, key->priv);
 key->set = true;
}
void p256new(p256key *key) {
 randbytes(key->priv, 32);
 p256pub(key);
}
static const uint8_t zero[32];
static size_t suite(uint8_t *out, const char *label, const uint8_t *data, size_t n, bool kem) {
 const size_t at = kem ? 12 : 17, len = strlen(label);
 memcpy(out, kem ? "HPKE-v1KEM\0\x10" : "HPKE-v1HPKE\0\x10\0\x1\0\x1", at);
 memcpy(out + at, label, len);
 memcpy(out + at + len, data, n);
 return at + len + n;
}
static void hpkext(uint8_t out[32], const uint8_t salt[32], const char *label, const uint8_t *ikm, size_t n, bool kem) {
 uint8_t *buf = malloc(n + 64);
 hmac256(out, salt, buf, suite(buf, label, ikm, n, kem));
 free(buf);
}
static void hpkexp(uint8_t *out, size_t n, const uint8_t prk[32], const char *label, const uint8_t *info, size_t infolen, bool kem) {
 uint8_t buf[512];
 writebe16(buf, (uint16_t)n);
 hkdf(out, n, prk, buf, 2 + suite(buf + 2, label, info, infolen, kem));
}
void p256from(p256key *key, const uint8_t ikm[32]) {
 uint8_t prk[32];
 hpkext(prk, zero, "dkp_prk", ikm, 32, true);
 hpkexp(key->priv, 32, prk, "candidate", zero, 1, true);
 p256pub(key);
}
static void hpkekeys(uint8_t key[16], uint8_t nonce[12], const uint8_t dh[32], const uint8_t enc[65], const uint8_t pk[65], const uint8_t *info, size_t infolen) {
 uint8_t context[130], prk[32], shared[32], schedule[65] = {}, secret[32];
 memcpy(context, enc, 65);
 memcpy(context + 65, pk, 65);
 hpkext(prk, zero, "eae_prk", dh, 32, true);
 hpkexp(shared, 32, prk, "shared_secret", context, 130, true);
 hpkext(schedule + 1, zero, "psk_id_hash", nullptr, 0, false);
 hpkext(schedule + 33, zero, "info_hash", info, infolen, false);
 hpkext(secret, shared, "secret", nullptr, 0, false);
 hpkexp(key, 16, secret, "key", schedule, 65, false);
 hpkexp(nonce, 12, secret, "base_nonce", schedule, 65, false);
}
void p256dh(uint8_t out[32], const uint8_t priv[32], const uint8_t peer[65]) {
 point t[16] = {{}, {mul(numload(peer + 1), p256r2), mul(numload(peer + 33), p256r2), mul(one, p256r2)}}, r = {};
 for(int i = 2; i < 16; ++i) t[i] = i % 2 ? pointadd(t[i - 1], t[1]) : pointdbl(t[i / 2]);
 for(int i = 0; i < 64; ++i) {
  for(int j = 0; j < 4; ++j) r = pointdbl(r);
  const int d = priv[i / 2] >> (i % 2 ? 0 : 4) & 15;
  if(d) r = pointadd(r, t[d]);
 }
 uint8_t full[65];
 pointout(full, r);
 memcpy(out, full + 1, 32);
}
size_t hpkeseal(const uint8_t to[65], const uint8_t *info, size_t infolen, const uint8_t *text, size_t n, uint8_t enc[65], uint8_t *out) {
 uint8_t dh[32], key[16], nonce[12];
 p256key ephemeral;
 p256new(&ephemeral);
 memcpy(enc, ephemeral.pub, 65);
 p256dh(dh, ephemeral.priv, to);
 hpkekeys(key, nonce, dh, enc, to, info, infolen);
 aead a;
 aeadinit(&a, key, 16, 16);
 return aeadseal(&a, out, nonce, text, n, nullptr, 0);
}
size_t hpkeopen(const p256key *key, const uint8_t *info, size_t infolen, const uint8_t *enc, size_t enclen, const uint8_t *box, size_t n, uint8_t *out) {
 if(enclen != 65) return 0;
 uint8_t dh[32], aeskey[16], nonce[12];
 p256dh(dh, key->priv, enc);
 hpkekeys(aeskey, nonce, dh, enc, key->pub, info, infolen);
 aead a;
 aeadinit(&a, aeskey, 16, 16);
 return aeadopen(&a, out, nonce, box, n);
}
size_t p256sign(const p256key *key, const uint8_t digest[32], uint8_t *out) {
 static const num r2 = {{0x83244c95be79eea2, 0x4699799c49bd6fa6, 0x2845b2392b6bec59, 0x66e12d94f3d95620}}, none = {};
 uint8_t k[32], full[65], parts[2][32];
 randbytes(k, 32);
 pointbase(full, k);
 const num r = addmod(numload(full + 1), none, p256n), rd = mulorder(mulorder(r, r2), numload(key->priv));
 numstore(parts[0], r);
 numstore(parts[1], mulorder(invert(mulorder(numload(k), r2), p256n, mulorder), addmod(addmod(numload(digest), none, p256n), rd, p256n)));
 size_t at = 2;
 for(int part = 0; part < 2; ++part) {
  const uint8_t *v = parts[part];
  size_t start = 0;
  while(!v[start]) ++start;
  out[at++] = 2;
  out[at++] = (uint8_t)(32 - start + (v[start] >= 128));
  if(v[start] >= 128) out[at++] = 0;
  memcpy(out + at, v + start, 32 - start);
  at += 32 - start;
 }
 out[0] = 0x30, out[1] = (uint8_t)(at - 2);
 return at;
}
[[gnu::always_inline]] static inline void bfrun(const bfkey *key, uint32_t *l, uint32_t *r, int n, bool seal) {
 for(int i = 0; i < 16; ++i)
  for(int k = 0; k < n; ++k) {
   const uint32_t x = l[k] ^ key->p[seal ? i : 17 - i];
   l[k] = r[k] ^ (((key->s[x >> 24] + key->s[256 + (x >> 16 & 255)]) ^ key->s[512 + (x >> 8 & 255)]) + key->s[768 + (x & 255)]);
   r[k] = x;
  }
 for(int k = 0; k < n; ++k) {
  const uint32_t x = l[k] ^ key->p[seal ? 16 : 1];
  l[k] = r[k] ^ key->p[seal ? 17 : 0];
  r[k] = x;
 }
}
void bfinit(bfkey *key, const uint8_t *data) {
 static const char *const pi[] = {
 "243f6a8885a308d313198a2e03707344a4093822299f31d0082efa98ec4e6c89452821e638d01377be5466cf34e90c6cc0ac29b7c97c50dd3f84d5b5b54709179216d5d98979fb1bd1310ba698dfb5ac2ffd72dbd01adfb7b"
 "8e1afed6a267e96ba7c9045f12c7f9924a19947b3916cf70801f2e2858efc16636920d871574e69a458fea3f4933d7e0d95748f728eb658718bcd5882154aee7b54a41dc25a59b59c30d5392af26013c5d1b023286085f0ca"
 "417918b8db38ef8e79dcb0603a180e6c9e0e8bb01e8a3ed71577c1bd314b2778af2fda55605c60e65525f3aa55ab945748986263e8144055ca396a2aab10b6b4cc5c341141e8cea15486af7c72e993b3ee1411636fbc2a2ba"
 "9c55d741831f6ce5c3e169b87931eafd6ba336c24cf5c7a325381289586773b8f48986b4bb9afc4bfe81b6628219361d809ccfb21a991487cac605dec8032ef845d5de98575b1dc262302eb651b8823893e81d396acc50f6d"
 "6ff383f442392e0b4482a484200469c8f04a9e1f9b5e21c66842f6e96c9a670c9c61abd388f06a51a0d2d8542f68960fa728ab5133a36eef0b6c137a3be4ba3bf0507efb2a98a1f1651d39af017666ca593e82430e888cee8"
 "619456f9fb47d84a5c33b8b5ebee06f75d885c12073401a449f56c16aa64ed3aa62363f77061bfedf72429b023d37d0d724d00a1248db0fead349f1c09b075372c980991b7b25d479d8f6e8def7e3fe501ab6794c3b976ce0"
 "bd04c006bac1a94fb6409f60c45e5c9ec2196a246368fb6faf3e6c53b51339b2eb3b52ec6f6dfc511f9b30952ccc814544af5ebd09bee3d004de334afd660f2807192e4bb3c0cba85745c8740fd20b5f39b9d3fbdb5579c0b"
 "d1a60320ad6a100c6402c7279679f25fefb1fa3cc8ea5e9f8db3222f83c7516dffd616b152f501ec8ad0552ab323db5fafd23876053317b483e00df829e5c57bbca6f8ca01a87562edf1769dbd542a8f6287effc3ac6732c6"
 "8c4f5573695b27b0bbca58c8e1ffa35db8f011a010fa3d98fd2183b84afcb56c2dd1d35b9a53e479b6f84565d28e49bc4bfb9790e1ddf2daa4cb7e3362fb1341cee4c6e8ef20cada36774c01d07e9efe2bf11fb495dbda4da"
 "e909198eaad8e716b93d5a0d08ed1d0afc725e08e3c5b2f8e7594b78ff6e2fbf2122b648888b812900df01c4fad5ea0688fc31cd1cff191b3a8c1ad2f2f2218be0e1777ea752dfe8b021fa1e5a0cc0fb56f74e818acf3d6ce"
 "89e299b4a84fe0fd13e0b77cc43b81d2ada8d9165fa2668095770593cc7314211a1477e6ad206577b5fa86c75442f5fb9d35cfebcdaf0c7b3e89a0d6411bd3ae1e7e4900250e2d2071b35e226800bb57b8e0af2464369bf00"
 "9b91e5563911d59dfa6aa78c14389d95a537f207d5ba202e5b9c5832603766295cfa911c819684e734a41b3472dca7b14a94a1b5100529a532915d60f573fbc9bc6e42b60a47681e6740008ba6fb5571be91ff296ec6b2a0d"
 "d915b6636521e7b9f9b6ff34052ec585566453b02d5da99f8fa108ba47996e85076a4b7a70e9b5b32944db75092ec4192623ad6ea6b049a7df7d9cee60b88fedb266ecaa8c71699a17ff5664526cc2b19ee1193602a575094"
 "c29a0591340e4183a3e3f54989a5b429d656b8fe4d699f73fd6a1d29c07efe830f54d2d38e6f0255dc14cdd20868470eb266382e9c6021ecc5e09686b3f3ebaefc93c9718146b6a70a1687f358452a0e286b79c5305aa5007"
 "373e07841c7fdeae5c8e7d44ec5716f2b8b03ada37f0500c0df01c1f040200b3ffae0cf51a3cb574b225837a58dc0921bdd19113f97ca92ff69432477322f547013ae5e58137c2dadcc8b576349af3dda7a94461460fd0030"
 "eecc8c73ea4751e41e238cd993bea0e2f3280bba1183eb3314e548b384f6db9086f420d03f60a04bf2cb8129024977c795679b072bcaf89afde9a771fd9930810",
 "b38bae12dccf3f2e5512721f2e6b7124501adde69f84cd877a5847187408da17bc9f9abce94b7d8cec7aec3adb851dfa63094366c464c3d2ef1c18473215d908dd433b3724c2ba1612a14d432a65c45150940002133ae4dd7"
 "1dff89e10314e5581ac77d65f11199b043556f1d7a3c76b3c11183b5924a509f28fe6ed97f1fbfa9ebabf2c1e153c6e86e34570eae96fb1860e5e0a5a3e2ab3771fe71c4e3d06fa2965dcb999e71d0f803e89d65266c8252e"
 "4cc9789c10b36ac6150eba94e2ea78a5fc3c531e0a2df4f2f74ea7361d2b3d1939260f19c279605223a708f71312b6ebadfe6eeac31f66e3bc4595a67bc883b17f37d1018cff28c332ddefbe6c5aa56558218568ab9802eec"
 "ea50fdb2f953b2aef7dad5b6e2f841521b62829076170ecdd4775619f151013cca830eb61bd960334fe1eaa0363cfb5735c904c70a239d59e9e0bcbaade14eecc86bc60622ca79cab5cabb2f3846e648b1eaf19bdf0caa023"
 "69b9655abb5040685a323c2ab4b3319ee9d5c021b8f79b540b19875fa09995f7997e623d7da8f837889a97e32d7711ed935f166812810e358829c7e61fd696dedfa17858ba9957f584a51b2272639b83c3ff1ac24696cdb30"
 "aeb532e30548fd948e46dbc312858ebf2ef34c6ffeafe28ed61ee7c3c735d4a14d9e864b7e342105d14203e13e045eee2b6a3aaabeadb6c4f15facb4fd0c742f442ef6abbb5654f3b1d41cd2105d81e799e86854dc7e44b47"
 "6a3d816250cf62a1f25b8d2646fc8883a0c1c7b6a37f1524c369cb749247848a0b5692b285095bbf00ad19489d1462b17423820e0058428d2a0c55f5ea1dadf43e233f70613372f0928d937e41d65fecf16c223bdb7cde375"
 "9cbee74604085f2a7ce77326ea607808419f8509ee8efd85561d99735a969a7aac50c06c25a04abfc800bcadc9e447a2ec3453484fdd567050e1e9ec9db73dbd3105588cd675fda79e3674340c5c43465713e38d83d28f89e"
 "f16dff20153e21e78fb03d4ae6e39f2bdb83adf7e93d5a68948140f7f64c261c94692934411520f77602d4f7bcf46b2ed4a20068d40824713320f46a43b7d4b7500061af1e39f62e9724454614214f74bf8b88404d95fc1d9"
 "6b591af70f4ddd366a02f45bfbc09ec03bd97857fac6dd031cb850496eb27b355fd3941da2547e6abca0a9a28507825530429f40a2c86dae9b66dfb68dc1462d7486900680ec0a427a18dee4f3ffea2e887ad8cb58ce0067a"
 "f4d6b6aace1e7cd3375fecce78a399406b2a4220fe9e35d9f385b9ee39d7ab3b124e8b1dc9faf74b6d185626a36631eae397b23a6efa74dd5b43326841e7f7ca7820fbfb0af54ed8feb397454056acba48952755533a3a208"
 "38d87fe6ba9b7d096954b55a867bca1159a58cca9296399e1db33a62a4a563f3125f95ef47e1c9029317cfdf8e80204272f7080bb155c05282ce395c11548e4c66d2248c1133fc70f86dc07f9c9ee41041f0f404779a45d88"
 "6e17325f51ebd59bc0d1f2bcc18f41113564257b7834602a9c60dff8e8a31f636c1b0e12b4c202e1329eaf664fd1cad181156b2395e0333e92e13b240b62eebeb92285b2a20ee6ba0d99de720c8c2da2f728d012784595b79"
 "4fd647d0862e7ccf5f05449a36f877d48fac39dfd27f33e8d1e0a476341992eff743a6f6eabf4f8fd37a812dc60a1ebddf8991be14cdb6e6b0dc67b55106d672c372765d43bdcd0e804f1290dc7cc00ffa3b5390f92690fed"
 "0b667b9ffbcedb7d9ca091cf0bd9155ea3bb132f88515bad247b9479bf763bd6eb37392eb3cc1159798026e297f42e312d6842ada7c66a2b3b12754ccc782ef11c6a124237b79251e706a1bbe64bfb63501a6b101811caedf"
 "a3d25bdd8e2e1c3c9444216590a121386d90cec6ed5abea2a64af674eda86a85fbebfe98864e4c3fe9dbc8057f0f7c08660787bf86003604dd1fd8346f6381fb0",
 "7745ae04d736fccc83426b33f01eab71b08041873c005e5f77a057bebde8ae2455464299bf582e614e58f48ff2ddfda2f474ef388789bdc25366f9c3c8b38e74b475f25546fcd9b97aeb26618b1ddf84846a0e79915f95e24"
 "66e598e20b457708cd55591c902de4cb90bace1bb8205d011a862487574a99eb77f19b6e0a9dc09662d09a1c4324633e85a1f0209f0be8c4a99a0251d6efe101ab93d1d0ba5a4dfa186f20f2868f169dcb7da83573906fea1"
 "e2ce9b4fcd7f5250115e01a70683faa002b5c40de6d0279af88c27773f8641c3604c0661a806b5f0177a28c0f586e0006058aa30dc7d6211e69ed72338ea6353c2dd94c2c21634bbcbee5690bcb6deebfc7da1ce591d766f0"
 "5e4094b7c018839720a3d7c927c2486e3725f724d9db91ac15bb4d39eb8fced54557808fca5b5d83d7cd34dad0fc41e50ef5eb161e6f8a28514d96c51133c6fd5c7e756e14ec4362abfceddc6c837d79a323492638212670e"
 "fa8e406000e03a39ce37d3faf5cfabc277375ac52d1b5cb0679e4fa33742d382274099bc9bbed5118e9dbf0f7315d62d1c7ec700c47bb78c1b6b21a19045b26eb1be6a366eb45748ab2fbc946e79c6a376d26549c2c8530ff"
 "8ee468dde7dd5730a1d4cd04dc62939bbdba9ba4650ac9526e8be5ee304a1fad5f06a2d519a63ef8ce29a86ee22c089c2b843242ef6a51e03aa9cf2d0a483c061ba9be96a4d8fe51550ba645bd62826a2f9a73a3ae14ba995"
 "86ef5562e9c72fefd3f752f7da3f046f6977fa0a5980e4a91587b086019b09e6ad3b3ee593e990fd5a9e34d7972cf0b7d9022b8b5196d5ac3a017da67dd1cf3ed67c7d2d281f9f25cfadf2b89b5ad6b4725a88f54ce029ac7"
 "1e019a5e647b0acfded93fa9be8d3c48d283b57ccf8d5662979132e28785f0191ed756055f7960e44e3d35e8c15056dd488f46dba03a161250564f0bdc3eb9e153c9057a297271aeca93a072a1b3f6d9b1e6321f5f59c66fb"
 "26dcf3197533d928b155fdf5035634828aba3cbb28517711c20ad9f8abcc5167ccad925f4de817513830dc8e379d58629320f991ea7a90c2fb3e7bce5121ce64774fbe32a8b6e37ec3293d4648de53696413e680a2ae0810d"
 "d6db22469852dfd09072166b39a460a6445c0dd586cdecf1c20c8ae5bbef7dd1b588d40ccd2017f6bb4e3bbdda26a7e3a59ff453e350a44bcb4cdd572eacea8fa6484bb8d6612aebf3c6f47d29be463542f5d9eaec2771bf6"
 "4e6370740e0d8de75b1357f8721671af537d5d4040cb084eb4e2cc34d2466a0115af84e1b0042895983a1d06b89fb4ce6ea0486f3f3b823520ab82011a1d4b277227f8611560b1e7933fdcbb3a792b344525bda08839e151c"
 "e794b2f32c9b7a01fbac9e01cc87ebcc7d1f6cf0111c3a1e8aac71a908749d44fbd9ad0dadecbd50ada380339c32ac69136678df9317ce0b12b4ff79e59b743f5bb3af2d519ff27d9459cbf97222c15e6fc2a0f91fc719b94"
 "1525fae59361ceb69cebc2a8645912baa8d1b6c1075ee3056a0c10d25065cb03a442e0ec6e0e1698db3b4c98a0be3278e9649f1f9532e0d392dfd3a0342b8971f21e1b0a74414ba3348cc5be7120c37632d8df359f8d9b992"
 "f2ee60b6f470fe3f11de54cda541edad891ce6279cfcd3e7e6f1618b166fd2c1d05848fd2c5f6fb2299f523f357a632762393a8353156cccd02acf081625a75ebb56e16369788d273ccde96629281b949d04c50901b71c656"
 "14e6c6c7bd327a140a45e1d006c3f27b9ac9aa53fd62a80f00bb25bfe235bdd2f671126905b2040222b6cbcf7ccd769c2b53113ec01640e3d338abbd602547adf0ba38209cf746ce7677afa1c52075606085cbfe4e8ae88dd"
 "87aaaf9b04cf9aa7e1948c25c02fb8a8c01c36ae4d6ebe1f990d4f869a65cdea03f09252dc208e69fb74e6132ce77e25b578fdfe33ac372e6"};
 const char *p = pi[0];
 for(size_t i = 0; i < 1042; ++i) {
  if(i == 348 || i == 696) p = pi[i / 348];
  uint32_t word = 0;
  for(size_t j = 0; j < 8; ++j) word = word << 4 | (uint32_t)((*p & 15) + (*p > '9' ? 9 : 0)), ++p;
  ((uint32_t *)key)[i] = word;
 }
 for(size_t i = 0; i < 18; ++i) key->p[i] ^= readbe32(data + i * 4 % 16);
 uint32_t l = 0, r = 0;
 for(size_t i = 0; i < 1042; i += 2) bfrun(key, &l, &r, 1, true), ((uint32_t *)key)[i] = l, ((uint32_t *)key)[i + 1] = r;
}
void bfopen(const bfkey *key, uint8_t *data) {
 uint32_t ivl = 0x00010203, ivr = 0x04050607;
 for(const uint8_t *end = data + 2048; data < end; data += 32) {
  uint32_t l[4], r[4], lastl[4], lastr[4];
  for(int k = 0; k < 4; ++k) lastl[k] = l[k] = readbe32(data + 8 * k), lastr[k] = r[k] = readbe32(data + 8 * k + 4);
  bfrun(key, l, r, 4, false);
  for(int k = 0; k < 4; ++k) writebe32(data + 8 * k, l[k] ^ ivl), writebe32(data + 8 * k + 4, r[k] ^ ivr), ivl = lastl[k], ivr = lastr[k];
 }
}
