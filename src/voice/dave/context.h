// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct dave_ctx dave_ctx;
typedef void (*dave_binary_sender)(void *user_data, uint8_t opcode, const uint8_t *data, size_t length);
typedef void (*dave_json_sender)(void *user_data, int opcode, int transition_id);
[[nodiscard]] dave_ctx *dave_ctx_create(const char *user_id, size_t user_id_length, uint64_t channel_id, void *user_data, dave_binary_sender send_binary,
                                        dave_json_sender send_json);
void dave_ctx_free(dave_ctx *context);
uint16_t dave_max_version(const dave_ctx *context);
bool dave_send_ready(const dave_ctx *context);
bool dave_awaiting_group(const dave_ctx *context);
void dave_audio_ssrc(dave_ctx *context, uint32_t ssrc);
void dave_session(dave_ctx *context, uint16_t version);
void prepare_epoch(dave_ctx *context, int transition_id, uint32_t epoch, uint16_t version);
void dave_prepare(dave_ctx *context, int transition_id, uint16_t version);
void dave_execute(dave_ctx *context, int transition_id);
void dave_user_joined(dave_ctx *context, const char *user_id, size_t user_id_length);
void dave_user_left(dave_ctx *context, const char *user_id, size_t user_id_length);
void dave_on_binary(dave_ctx *context, uint8_t opcode, const uint8_t *data, size_t length);
bool dave_encrypt_opus(dave_ctx *context, uint32_t ssrc, const uint8_t *opus, size_t opus_length, uint8_t *encrypted, size_t *enc_length);
