// SPDX-License-Identifier: Apache-2.0
#include "crypto.h"
#include <openssl/aead.h>
#include <openssl/evp.h>
#include <stdlib.h>
struct crypto_aead_ctx {
 EVP_AEAD_CTX aead;
 bool key_ready;
};
voiceaead *aead_create(void) { return calloc(1, sizeof(voiceaead)); }
static void aead_reset(voiceaead *context) {
 if(context && context->key_ready) {
  EVP_AEAD_CTX_cleanup(&context->aead);
  context->key_ready = false;
 }
}
bool aead_set_key(voiceaead *context, bool xchacha, const uint8_t *key, size_t key_length) {
 aead_reset(context);
 context->key_ready = EVP_AEAD_CTX_init(&context->aead, xchacha ? EVP_aead_xchacha20_poly1305() : EVP_aead_aes_256_gcm(), key, key_length, 16, nullptr) == 1;
 return context->key_ready;
}
void aead_free(voiceaead *context) {
 aead_reset(context);
 free(context);
}
bool aead_encrypt(voiceaead *context, uint8_t *ciphertext, size_t cipher_cap, size_t *ciphertext_size, const uint8_t *message, size_t message_length,
                  const uint8_t *additional_data, size_t aad_length, const uint8_t *nonce, size_t nonce_length) {
 return EVP_AEAD_CTX_seal(&context->aead, ciphertext, ciphertext_size, cipher_cap, nonce, nonce_length, message, message_length, additional_data, aad_length) == 1;
}
