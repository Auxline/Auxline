// SPDX-License-Identifier: Apache-2.0
#pragma once
typedef struct {
 u32 h[8];
 u64 len;
 u8 buf[64];
} shactx;
void shainit(shactx *c);
void shaadd(shactx *c, const void *data, uz n);
void shaend(shactx *c, u8 out[32]);
void sha256(u8 out[32], const void *data, uz n);
void sha1(u8 out[20], const void *a, uz an, const void *b, uz bn);
void md5(u8 out[16], const void *data, uz n);
void hmac256(u8 out[32], const u8 key[32], const u8 *data, uz n);
void hkdf(u8 *out, uz n, const u8 secret[32], const u8 *info, uz infolen);
void base64enc(u8 *out, const u8 *data, uz n);
void base64dec(u8 *out, uz *outlen, const u8 *data, uz n);
typedef u8 b16 simd(16);
typedef u64 two simd(16);
typedef struct {
 b16 rk[15];
 two h[4];
 int rounds;
 uz tag;
} aead;
void aeadinit(aead *a, const u8 *key, uz size, uz tag);
uz aeadseal(const aead *a, u8 *out, const u8 *nonce, const u8 *in, uz n, const u8 *ad, uz adlen);
uz aeadopen(const aead *a, u8 *out, const u8 *nonce, const u8 *in, uz n);
void aeadpart(const aead *a, const u8 *nonce, u8 *data, uz n, uz from);
typedef struct {
 u8 priv[32], pub[65];
 bool set;
} p256key;
void p256new(p256key *key);
void p256from(p256key *key, const u8 ikm[32]);
uz p256sign(const p256key *key, const u8 digest[32], u8 *out);
void p256dh(u8 out[32], const u8 priv[32], const u8 peer[65]);
uz hpkeseal(const u8 to[65], const u8 *info, uz infolen, const u8 *text, uz n, u8 enc[65], u8 *out);
uz hpkeopen(const p256key *key, const u8 *info, uz infolen, const u8 *enc, uz enclen, const u8 *box, uz n, u8 *out);
typedef struct { u32 p[18], s[1024]; } bfkey;
void bfinit(bfkey *key, const u8 *data);
void bfopen(const bfkey *key, u8 *data);
