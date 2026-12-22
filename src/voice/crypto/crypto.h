// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static constexpr size_t crypto_key_bytes = 32;
typedef struct crypto_aead_ctx voiceaead;
[[nodiscard]] voiceaead *aead_create(void);
bool aead_set_key(voiceaead *context, bool xchacha, const uint8_t *key, size_t key_length);
void aead_free(voiceaead *context);
bool aead_encrypt(voiceaead *context, uint8_t *ciphertext, size_t cipher_cap, size_t *ciphertext_size, const uint8_t *message, size_t message_length,
                  const uint8_t *additional_data, size_t aad_length, const uint8_t *nonce, size_t nonce_length);
