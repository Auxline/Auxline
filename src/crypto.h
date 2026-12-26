// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
void randbytes(void *out, size_t n);
typedef struct {
 uint32_t h[8];
 uint64_t len;
 uint8_t buf[64];
} shactx;
void shainit(shactx *c);
void shaadd(shactx *c, const void *data, size_t n);
void shaend(shactx *c, uint8_t out[32]);
void sha256(uint8_t out[32], const void *data, size_t n);
void sha1(uint8_t out[20], const void *a, size_t an, const void *b, size_t bn);
void md5(uint8_t out[16], const void *data, size_t n);
void hmac256(uint8_t out[32], const uint8_t key[32], const uint8_t *data, size_t n);
void hkdf(uint8_t *out, size_t n, const uint8_t secret[32], const uint8_t *info, size_t infolen);
void base64enc(uint8_t *out, const uint8_t *data, size_t n);
void base64dec(uint8_t *out, size_t *outlen, const uint8_t *data, size_t n);
typedef uint8_t b16 [[gnu::vector_size(16)]];
typedef uint64_t two [[gnu::vector_size(16)]];
typedef struct {
 b16 rk[15];
 two h[4];
 int rounds;
 size_t tag;
} aead;
void aeadinit(aead *a, const uint8_t *key, size_t size, size_t tag);
size_t aeadseal(const aead *a, uint8_t *out, const uint8_t *nonce, const uint8_t *in, size_t n, const uint8_t *ad, size_t adlen);
size_t aeadopen(const aead *a, uint8_t *out, const uint8_t *nonce, const uint8_t *in, size_t n);
void aeadpart(const aead *a, const uint8_t *nonce, uint8_t *data, size_t n, size_t from);
typedef struct {
 uint8_t priv[32], pub[65];
 bool set;
} p256key;
void p256new(p256key *key);
void p256from(p256key *key, const uint8_t ikm[32]);
size_t p256sign(const p256key *key, const uint8_t digest[32], uint8_t *out);
void p256dh(uint8_t out[32], const uint8_t priv[32], const uint8_t peer[65]);
size_t hpkeseal(const uint8_t to[65], const uint8_t *info, size_t infolen, const uint8_t *text, size_t n, uint8_t enc[65], uint8_t *out);
size_t hpkeopen(const p256key *key, const uint8_t *info, size_t infolen, const uint8_t *enc, size_t enclen, const uint8_t *box, size_t n, uint8_t *out);
typedef struct { uint32_t p[18], s[1024]; } bfkey;
void bfinit(bfkey *key, const uint8_t *data);
void bfopen(const bfkey *key, uint8_t *data);
