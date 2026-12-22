// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "voice.h"
#include <stddef.h>
typedef struct {
 char host[251];
 size_t host_length;
 char target[sizeof("/18446744073709551615?v=8")];
 size_t target_length;
 int port;
} gateway_endpoint;
bool endpoint_parse(const char *text, size_t text_length, gateway_endpoint *endpoint);
typedef struct gateway_creds {
 gateway_endpoint endpoint;
 char bot_user_id[21];
 char guild_id[21];
 char *auth;
 uint16_t token_length;
 uint16_t session_length;
 uint64_t channel_id;
} gateway_creds;
bool creds_copy(gateway_creds *stored, const voice_creds *credentials);
void creds_clear(gateway_creds *stored);
