// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static constexpr size_t crypto_key_bytes = 32;
static constexpr size_t fingerprint_bytes = 32;
bool crypto_random(void *buffer, size_t length);
bool random_uniform(uint32_t upper_bound, uint32_t *value);
bool crypto_fingerprint(const uint8_t *data, size_t length, uint8_t digest[fingerprint_bytes]);
typedef struct crypto_aead_ctx VoiceAead;
[[nodiscard]] VoiceAead *aead_create(void);
bool aead_set_key(VoiceAead *context, bool xchacha, const uint8_t *key, size_t key_length);
void aead_free(VoiceAead *context);
bool has_aesgcm(void);
bool aead_encrypt(VoiceAead *context, uint8_t *ciphertext, size_t cipher_cap, size_t *ciphertext_size, const uint8_t *message, size_t message_length,
                  const uint8_t *additional_data, size_t aad_length, const uint8_t *nonce, size_t nonce_length);
