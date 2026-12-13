// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "voice.h"
#include "endpoint.h"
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
