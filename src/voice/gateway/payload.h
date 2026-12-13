// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef enum payload_status : uint32_t { payload_ok = 0, payload_invalid_in, payload_too_small } payload_status;
payload_status payload_heartbeat(int64_t nonce, int sequence, uint8_t *output, size_t output_capacity, size_t *output_length);
payload_status payload_speaking(bool speaking, uint32_t ssrc, uint8_t *output, size_t output_capacity, size_t *output_length);
payload_status payload_select_udp(const char *address, size_t address_length, uint16_t port, bool aes, uint8_t *output, size_t output_capacity, size_t *output_length);
payload_status payload_identify(const char *guild, size_t guild_length, const char *user, size_t user_length, const char *session, size_t session_length, const char *token,
                                size_t token_length, uint16_t version, uint8_t *output, size_t output_capacity, size_t *output_length);
