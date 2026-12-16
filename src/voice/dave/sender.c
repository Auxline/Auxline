// SPDX-License-Identifier: Apache-2.0
#include "sender.h"
#include <openssl/aead.h>
#include <openssl/crypto.h>
#include <openssl/digest.h>
#include <openssl/hkdf.h>
#include <stdlib.h>
#include <string.h>
struct sender {
 EVP_AEAD_CTX aead;
 uint8_t secret[32];
 size_t secret_n;
 uint64_t next;
 int ready;
};
static int derive(const struct sender *s, const char *name, uint32_t g, uint8_t *out, size_t n) {
 uint8_t info[24] = {0, (uint8_t)n};
 const size_t name_n = strlen(name);
 info[2] = (uint8_t)(8 + name_n);
 memcpy(info + 3, "MLS 1.0 ", 8);
 memcpy(info + 11, name, name_n);
 size_t p = 11 + name_n;
 info[p++] = 4;
 info[p++] = (uint8_t)(g >> 24);
 info[p++] = (uint8_t)(g >> 16);
 info[p++] = (uint8_t)(g >> 8);
 info[p++] = (uint8_t)g;
 return HKDF_expand(out, n, EVP_sha256(), s->secret, s->secret_n, info, p);
}
struct sender *sender_new(const uint8_t base[16]) {
 struct sender *s = calloc(1, sizeof(*s));
 if(s) {
  memcpy(s->secret, base, 16);
  s->secret_n = 16;
  s->next = 1;
 }
 return s;
}
void sender_free(struct sender *s) {
 EVP_AEAD_CTX_cleanup(&s->aead);
 OPENSSL_cleanse(s, sizeof(*s));
 free(s);
}
size_t sender_seal(struct sender *s, const uint8_t *in, size_t n, uint8_t *out) {
 if(s->next >= (UINT64_C(1) << 56)) return 0;
 const uint64_t counter = s->next++;
 uint32_t t = (uint32_t)counter;
 if(!s->ready || !(t & 0xffffff)) {
  uint8_t key[16], next[32];
  uint32_t generation = (uint32_t)(counter >> 24);
  if(!derive(s, "key", generation, key, sizeof(key)) || !derive(s, "secret", generation, next, sizeof(next))) {
   OPENSSL_cleanse(key, sizeof(key));
   OPENSSL_cleanse(next, sizeof(next));
   s->next = UINT64_C(1) << 56;
   return 0;
  }
  if(s->ready) EVP_AEAD_CTX_cleanup(&s->aead);
  s->ready = EVP_AEAD_CTX_init(&s->aead, EVP_aead_aes_128_gcm(), key, sizeof(key), 8, 0);
  OPENSSL_cleanse(key, sizeof(key));
  memcpy(s->secret, next, sizeof(next));
  OPENSSL_cleanse(next, sizeof(next));
  s->secret_n = sizeof(next);
  if(!s->ready) {
   s->next = UINT64_C(1) << 56;
   return 0;
  }
 }
 uint8_t nonce[12] = {};
 for(unsigned j = 0; j < 4; j++) nonce[8 + j] = (uint8_t)(t >> (8 * j));
 size_t p = 0;
 if(!EVP_AEAD_CTX_seal(&s->aead, out, &p, n + 8, nonce, sizeof(nonce), in, n, 0, 0) || p != n + 8) return 0;
 uint8_t count = 11;
 do {
  const uint8_t b = (uint8_t)(t & 127);
  t >>= 7;
  out[p++] = b | (t ? 128 : 0);
  count++;
 } while(t);
 out[p++] = count;
 out[p++] = 250;
 out[p++] = 250;
 return p;
}
