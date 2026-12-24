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
static void sha256block(uint32_t h[8], const uint8_t *p) {
 static const uint32_t k[64] = {0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
                                0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
                                0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
                                0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
                                0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
                                0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
 uint32_t w[64], a, b, c, d, e, f, g, hh;
 for(int i = 0; i < 16; ++i) w[i] = readbe32(p + 4 * i);
#pragma clang loop vectorize(disable) unroll(full)
 for(int i = 16; i < 64; ++i) {
  const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ w[i - 15] >> 3, s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ w[i - 2] >> 10;
  w[i] = w[i - 16] + s0 + w[i - 7] + s1;
 }
 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
#pragma clang loop unroll(full)
 for(int i = 0; i < 64; ++i) {
  const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25), ch = (e & f) ^ (~e & g), t1 = hh + s1 + ch + k[i] + w[i];
  const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22), maj = (a & b) ^ (a & c) ^ (b & c), t2 = s0 + maj;
  hh = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
 }
 h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += hh;
}
void sha256init(sha256ctx *c) { *c = (sha256ctx){{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}, 0, {}}; }
void sha256add(sha256ctx *c, const void *data, size_t n) {
 const uint8_t *p = data;
 size_t at = c->len & 63;
 c->len += n;
 if(at) {
  const size_t take = n < 64 - at ? n : 64 - at;
  memcpy(c->buf + at, p, take);
  p += take, n -= take, at += take;
  if(at == 64) sha256block(c->h, c->buf);
  else return;
 }
 while(n >= 64) sha256block(c->h, p), p += 64, n -= 64;
 memcpy(c->buf, p, n);
}
void sha256end(sha256ctx *c, uint8_t out[32]) {
 const uint64_t bits = c->len * 8;
 size_t at = c->len & 63;
 c->buf[at++] = 0x80;
 if(at > 56) {
  memset(c->buf + at, 0, 64 - at);
  sha256block(c->h, c->buf);
  at = 0;
 }
 memset(c->buf + at, 0, 56 - at);
 for(int i = 0; i < 8; ++i) c->buf[56 + i] = (uint8_t)(bits >> (7 - i) * 8);
 sha256block(c->h, c->buf);
 for(int i = 0; i < 8; ++i) writebe32(out + 4 * i, c->h[i]);
}
void sha256(uint8_t out[32], const void *data, size_t n) {
 sha256ctx c;
 sha256init(&c);
 sha256add(&c, data, n);
 sha256end(&c, out);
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
 sha256ctx c;
 sha256init(&c);
 for(int i = 0; i < 64; ++i) pad[i] ^= 0x36;
 sha256add(&c, pad, 64);
 sha256add(&c, data, n);
 sha256end(&c, inner);
 sha256init(&c);
 for(int i = 0; i < 64; ++i) pad[i] ^= 0x36 ^ 0x5c;
 sha256add(&c, pad, 64);
 sha256add(&c, inner, 32);
 sha256end(&c, out);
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
size_t base64enc(uint8_t *out, const uint8_t *data, size_t n) {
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
 return at;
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
static uint32_t loadle32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
typedef uint32_t four [[gnu::vector_size(16)]];
typedef uint32_t lanes [[gnu::vector_size(32)]];
#ifdef __x86_64__
static b16 aesround(b16 s, b16 key) { return (b16)_mm_aesenc_si128((__m128i)s, (__m128i)key); }
static b16 aeslast(b16 s, b16 key) { return (b16)_mm_aesenclast_si128((__m128i)s, (__m128i)key); }
static two clmul(two a, two b) { return (two)_mm_clmulepi64_si128((__m128i)a, (__m128i)b, 0); }
#else
static b16 aesround(b16 s, b16 key) { return vaesmcq_u8(vaeseq_u8(s, (b16){})) ^ key; }
static b16 aeslast(b16 s, b16 key) { return vaeseq_u8(s, (b16){}) ^ key; }
static two clmul(two a, two b) { return (two)vmull_p64(a[0], b[0]); }
#endif
static void aesinit(aead *a) {
 uint32_t w[44];
 memcpy(w, a->key, 16);
 for(int i = 4, rcon = 1; i < 44; ++i) {
  uint32_t t = w[i - 1];
  if(!(i % 4)) {
   b16 s;
   memcpy(&s, (const uint32_t[4]){t, t, t, t}, 16);
   s = aeslast(s, (b16){});
   memcpy(&t, &s, 4);
   t = rotr(t, 8) ^ (uint32_t)rcon;
   rcon = rcon << 1 ^ (rcon >> 7) * 0x11b;
  }
  w[i] = w[i - 4] ^ t;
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
 for(int i = 1; i < 10; ++i) s = aesround(s, a->rk[i]);
 return aeslast(s, a->rk[10]);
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
static void aesctr(const aead *a, const uint8_t *nonce, const uint8_t *in, uint8_t *out, size_t n) {
 four from = spot(nonce);
 for(uint32_t at = 2;; at += 8, in += 128, out += 128, n -= 128) {
  b16 s[8], m;
  for(uint32_t i = 0; i < 8; ++i) from[3] = __builtin_bswap32(at + i), s[i] = (b16)from ^ a->rk[0];
  for(int j = 1; j < 10; ++j)
   for(int i = 0; i < 8; ++i) s[i] = aesround(s[i], a->rk[j]);
  for(int i = 0; i < 8; ++i) s[i] = aeslast(s[i], a->rk[10]);
  if(n < 128) {
   for(size_t i = 0; i < n; ++i) out[i] = in[i] ^ ((const uint8_t *)s)[i];
   return;
  }
  for(int i = 0; i < 8; ++i) memcpy(&m, in + 16 * i, 16), m ^= s[i], memcpy(out + 16 * i, &m, 16);
 }
}
static lanes spin(lanes x, int n) { return x << n | x >> (32 - n); }
static void quarter(lanes s[16], int a, int b, int c, int d) {
 s[a] += s[b], s[d] = spin(s[d] ^ s[a], 16);
 s[c] += s[d], s[b] = spin(s[b] ^ s[c], 12);
 s[a] += s[b], s[d] = spin(s[d] ^ s[a], 8);
 s[c] += s[d], s[b] = spin(s[b] ^ s[c], 7);
}
static void fill(lanes s[16], const uint8_t key[32], const uint8_t tail[16]) {
 static const uint32_t head[4] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
 for(int i = 0; i < 16; ++i) s[i] = (lanes){} + (i < 4 ? head[i] : loadle32(i < 12 ? key + 4 * (i - 4) : tail + 4 * (i - 12)));
}
static void mixup(lanes s[16]) {
 for(int i = 0; i < 10; ++i) {
  quarter(s, 0, 4, 8, 12), quarter(s, 1, 5, 9, 13), quarter(s, 2, 6, 10, 14), quarter(s, 3, 7, 11, 15);
  quarter(s, 0, 5, 10, 15), quarter(s, 1, 6, 11, 12), quarter(s, 2, 7, 8, 13), quarter(s, 3, 4, 9, 14);
 }
}
static void chacha(const uint8_t key[32], const uint8_t nonce[12], uint8_t first[32], const uint8_t *in, uint8_t *out, size_t n) {
 uint8_t tail[16] = {};
 memcpy(tail + 4, nonce, 12);
 lanes s[16], w[16];
 fill(s, key, tail);
 s[12] += (lanes){0, 1, 2, 3, 4, 5, 6, 7};
 for(size_t at = 64;; at = 0, s[12] += 8) {
  lanes z[16], pad[16];
  memcpy(w, s, sizeof(w));
  mixup(w);
  for(int i = 0; i < 16; ++i) w[i] += s[i];
  for(int k = 0; k < 3; ++k, memcpy(w, z, sizeof(w)))
   for(int i = 0; i < 16; i += i % 4 == 3 ? 5 : 1) {
    lanes *to = z + i / 8 * 8 + i % 8 * 2;
    to[0] = __builtin_shufflevector(w[i], w[i + 4], 0, 8, 1, 9, 2, 10, 3, 11);
    to[1] = __builtin_shufflevector(w[i], w[i + 4], 4, 12, 5, 13, 6, 14, 7, 15);
   }
  for(int i = 0; i < 16; ++i) pad[i] = w[i / 2 + i % 2 * 8];
  if(at) memcpy(first, pad, 32);
  const size_t take = n < 512 - at ? n : 512 - at;
  for(size_t i = 0; i < take; ++i) out[i] = in[i] ^ ((const uint8_t *)pad)[at + i];
  in += take, out += take;
  if(!(n -= take)) return;
 }
}
static void poly1305(const uint8_t key[32], const uint8_t *ad, size_t adlen, const uint8_t *ct, size_t n, uint8_t tag[16]) {
 uint64_t k[4], h[3] = {};
 memcpy(k, key, 32);
 k[0] &= 0x0ffffffc0fffffffULL, k[1] &= 0x0ffffffc0ffffffcULL;
 const uint64_t five = k[1] + (k[1] >> 2), sizes[2] = {adlen, n};
 const uint8_t *parts[3] = {ad, ct, (const uint8_t *)sizes};
 const size_t lens[3] = {adlen, n, 16};
 unsigned __int128 t;
 for(int part = 0; part < 3; ++part) {
  for(size_t off = 0; off < lens[part]; off += 16) {
   uint64_t m[2] = {};
   memcpy(m, parts[part] + off, lens[part] - off < 16 ? lens[part] - off : 16);
   h[0] = (uint64_t)(t = (unsigned __int128)h[0] + m[0]);
   h[1] = (uint64_t)(t = (t >> 64) + h[1] + m[1]);
   h[2] += (uint64_t)(t >> 64) + 1;
   const unsigned __int128 low = (unsigned __int128)h[0] * k[0] + (unsigned __int128)h[1] * five;
   const unsigned __int128 high = (unsigned __int128)h[0] * k[1] + (unsigned __int128)h[1] * k[0] + h[2] * five + (low >> 64);
   h[2] = h[2] * k[0] + (uint64_t)(high >> 64);
   h[0] = (uint64_t)(t = (unsigned __int128)(uint64_t)low + (h[2] >> 2) + (h[2] & ~3ULL));
   h[1] = (uint64_t)(t = (t >> 64) + (uint64_t)high);
   h[2] = (h[2] & 3) + (uint64_t)(t >> 64);
  }
 }
 t = (unsigned __int128)h[0] + 5;
 t = (t >> 64) + h[1];
 const uint64_t wrap = (h[2] + (uint64_t)(t >> 64)) >> 2 ? 5 : 0;
 h[0] = (uint64_t)(t = (unsigned __int128)h[0] + wrap);
 h[1] += (uint64_t)(t >> 64);
 h[0] = (uint64_t)(t = (unsigned __int128)h[0] + k[2]);
 h[1] += k[3] + (uint64_t)(t >> 64);
 memcpy(tag, h, 16);
}
static void hchacha(const uint8_t key[32], const uint8_t nonce[16], uint8_t out[32]) {
 lanes s[4] = {{0x61707865, 0x3320646e, 0x79622d32, 0x6b206574}};
 memcpy(&s[1], key, 16), memcpy(&s[2], key + 16, 16), memcpy(&s[3], nonce, 16);
 for(int i = 0; i < 20; ++i) {
  quarter(s, 0, 1, 2, 3);
  const lanes b = s[1], d = s[3];
  s[1] = i % 2 ? __builtin_shufflevector(b, b, 3, 0, 1, 2, 4, 5, 6, 7) : __builtin_shufflevector(b, b, 1, 2, 3, 0, 4, 5, 6, 7);
  s[2] = __builtin_shufflevector(s[2], s[2], 2, 3, 0, 1, 4, 5, 6, 7);
  s[3] = i % 2 ? __builtin_shufflevector(d, d, 1, 2, 3, 0, 4, 5, 6, 7) : __builtin_shufflevector(d, d, 3, 0, 1, 2, 4, 5, 6, 7);
 }
 memcpy(out, &s[0], 16), memcpy(out + 16, &s[3], 16);
}
void aeadinit(aead *a, int kind, const uint8_t *key, size_t tag) {
 *a = (aead){.kind = kind, .tag = tag};
 memcpy(a->key, key, kind == aesgcm ? 16 : 32);
 if(kind != aesgcm) return;
 aesinit(a);
 const two h = (two)back(aesone(a, (b16){}));
 const uint64_t over = h[1] >> 63;
 a->h[0] = (two){h[0] << 1 ^ over, (h[1] << 1 | h[0] >> 63) ^ over * 0xc200000000000000};
 for(int i = 1; i < 4; ++i) {
  const two p = a->h[i - 1], q = a->h[0];
  a->h[i] = fold(clmul(p, q), clmul(flip(p), q) ^ clmul(p, flip(q)), clmul(flip(p), flip(q)));
 }
}
size_t aeadseal(const aead *a, uint8_t *out, const uint8_t *nonce, const uint8_t *in, size_t n, const uint8_t *ad, size_t adlen) {
 uint8_t tag[16], key[32], no[12] = {}, poly[32];
 if(a->kind == aesgcm) aesctr(a, nonce, in, out, n), ghash(a, nonce, ad, adlen, out, n, tag);
 else {
  hchacha(a->key, nonce, key);
  memcpy(no + 4, nonce + 16, 8);
  chacha(key, no, poly, in, out, n);
  poly1305(poly, ad, adlen, out, n, tag);
 }
 memcpy(out + n, tag, a->tag);
 return n + a->tag;
}
size_t aeadopen(const aead *a, uint8_t *out, const uint8_t *nonce, const uint8_t *in, size_t n) {
 aesctr(a, nonce, in, out, n - a->tag);
 return n - a->tag;
}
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
static void hpkeextract(uint8_t out[32], const uint8_t salt[32], const char *label, const uint8_t *ikm, size_t n, bool kem) {
 uint8_t *buf = malloc(n + 64);
 hmac256(out, salt, buf, suite(buf, label, ikm, n, kem));
 free(buf);
}
static void hpkeexpand(uint8_t *out, size_t n, const uint8_t prk[32], const char *label, const uint8_t *info, size_t infolen, bool kem) {
 uint8_t buf[512];
 writebe16(buf, (uint16_t)n);
 hkdf(out, n, prk, buf, 2 + suite(buf + 2, label, info, infolen, kem));
}
void p256from(p256key *key, const uint8_t ikm[32]) {
 uint8_t prk[32];
 hpkeextract(prk, zero, "dkp_prk", ikm, 32, true);
 hpkeexpand(key->priv, 32, prk, "candidate", zero, 1, true);
 p256pub(key);
}
static void hpkekeys(uint8_t key[16], uint8_t nonce[12], const uint8_t dh[32], const uint8_t enc[65], const uint8_t pk[65], const uint8_t *info, size_t infolen) {
 uint8_t context[130], prk[32], shared[32], schedule[65] = {}, secret[32];
 memcpy(context, enc, 65);
 memcpy(context + 65, pk, 65);
 hpkeextract(prk, zero, "eae_prk", dh, 32, true);
 hpkeexpand(shared, 32, prk, "shared_secret", context, 130, true);
 hpkeextract(schedule + 1, zero, "psk_id_hash", nullptr, 0, false);
 hpkeextract(schedule + 33, zero, "info_hash", info, infolen, false);
 hpkeextract(secret, shared, "secret", nullptr, 0, false);
 hpkeexpand(key, 16, secret, "key", schedule, 65, false);
 hpkeexpand(nonce, 12, secret, "base_nonce", schedule, 65, false);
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
 aeadinit(&a, aesgcm, key, 16);
 return aeadseal(&a, out, nonce, text, n, nullptr, 0);
}
size_t hpkeopen(const p256key *key, const uint8_t *info, size_t infolen, const uint8_t *enc, size_t enclen, const uint8_t *box, size_t n, uint8_t *out) {
 if(enclen != 65) return 0;
 uint8_t dh[32], aeskey[16], nonce[12];
 p256dh(dh, key->priv, enc);
 hpkekeys(aeskey, nonce, dh, enc, key->pub, info, infolen);
 aead a;
 aeadinit(&a, aesgcm, aeskey, 16);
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
