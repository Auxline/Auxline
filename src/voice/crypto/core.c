// SPDX-License-Identifier: Apache-2.0
#include "crypto.h"
#include <openssl/aead.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdlib.h>
struct crypto_aead_ctx {
 EVP_AEAD_CTX aead;
 bool key_ready;
};
bool crypto_random(void *buffer, size_t length) { return RAND_bytes(buffer, length) == 1; }
bool random_uniform(uint32_t upper_bound, uint32_t *value) {
 const uint32_t threshold = (uint32_t)(0U - upper_bound) % upper_bound;
 for(;;) {
  uint32_t sample = 0;
  if(!crypto_random(&sample, sizeof(sample))) return false;
  if(sample >= threshold) {
   *value = sample % upper_bound;
   return true;
  }
 }
}
bool crypto_fingerprint(const uint8_t *data, size_t length, uint8_t digest[fingerprint_bytes]) { return EVP_Digest(data, length, digest, nullptr, EVP_sha256(), nullptr) == 1; }
VoiceAead *aead_create(void) { return calloc(1, sizeof(VoiceAead)); }
static void aead_reset(VoiceAead *context) {
 if(context && context->key_ready) {
  EVP_AEAD_CTX_cleanup(&context->aead);
  context->key_ready = false;
 }
}
bool aead_set_key(VoiceAead *context, bool xchacha, const uint8_t *key, size_t key_length) {
 aead_reset(context);
 context->key_ready = EVP_AEAD_CTX_init(&context->aead, xchacha ? EVP_aead_xchacha20_poly1305() : EVP_aead_aes_256_gcm(), key, key_length, 16, nullptr) == 1;
 return context->key_ready;
}
void aead_free(VoiceAead *context) {
 aead_reset(context);
 free(context);
}
bool has_aesgcm(void) { return EVP_AEAD_key_length(EVP_aead_aes_256_gcm()) == crypto_key_bytes && EVP_AEAD_nonce_length(EVP_aead_aes_256_gcm()) == 12; }
bool aead_encrypt(VoiceAead *context, uint8_t *ciphertext, size_t cipher_cap, size_t *ciphertext_size, const uint8_t *message, size_t message_length,
                  const uint8_t *additional_data, size_t aad_length, const uint8_t *nonce, size_t nonce_length) {
 return EVP_AEAD_CTX_seal(&context->aead, ciphertext, ciphertext_size, cipher_cap, nonce, nonce_length, message, message_length, additional_data, aad_length) == 1;
}
