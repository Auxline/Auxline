// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "crypto.h"
static constexpr size_t rtp_header_bytes = 12;
typedef enum voice_cipher : uint8_t { voice_cipher_none = 0, aes256gcm = 1, xchacha20poly1305 = 2 } voice_cipher;
static inline const char *cipher_mode(voice_cipher cipher) { return cipher == aes256gcm ? "aead_aes256_gcm_rtpsize" : "aead_xchacha20_poly1305_rtpsize"; }
bool encrypt_rtp(VoiceAead *context, voice_cipher cipher, uint8_t *packet, size_t message_length, uint32_t nonce_counter, size_t *packet_size);
