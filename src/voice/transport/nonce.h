// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct VoiceRtpNonceEntry VoiceRtpNonceEntry;
typedef struct {
 VoiceRtpNonceEntry *entries;
 size_t capacity;
 size_t count;
 size_t active_index;
 bool has_active;
} rtp_nonces;
bool nonces_install(rtp_nonces *history, const uint8_t *key, size_t key_length);
void nonces_free(rtp_nonces *history);
void nonces_disable(rtp_nonces *history);
bool nonces_ready(const rtp_nonces *history);
bool nonces_next(rtp_nonces *history, uint32_t *next);
