// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "crypto.h"
#include <stddef.h>
#include <stdint.h>
typedef struct rtpnonce rtpnonce;
typedef struct {
 rtpnonce *entries;
 size_t capacity;
 size_t count;
 size_t active_index;
 bool has_active;
} rtp_nonces;
bool nonces_install(rtp_nonces *history, const uint8_t *key, size_t key_length);
void nonces_free(rtp_nonces *history);
void nonces_disable(rtp_nonces *history);
bool nonces_next(rtp_nonces *history, uint32_t *next);
static constexpr size_t rtp_header_bytes = 12;
typedef enum voice_cipher : uint8_t { voice_cipher_none = 0, aes256gcm = 1, xchacha20poly1305 = 2 } voice_cipher;
static inline const char *cipher_mode(voice_cipher cipher) { return cipher == aes256gcm ? "aead_aes256_gcm_rtpsize" : "aead_xchacha20_poly1305_rtpsize"; }
bool encrypt_rtp(voiceaead *context, voice_cipher cipher, uint8_t *packet, size_t message_length, uint32_t nonce_counter, size_t *packet_size);
