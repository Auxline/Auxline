// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "server.h"
#include "webcurl.h"
typedef struct ws_payload {
 unsigned int status;
 bool close_connection;
 webcurl_bytes mime, body;
 uint8_t storage[];
} ws_payload;
[[nodiscard]] ws_payload *ws_payload_create(unsigned int status, const char *content_type, const void *body, size_t body_length, bool close_connection, size_t *allocated);
