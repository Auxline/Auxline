// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
#include <stddef.h>
#include <stdint.h>
typedef struct HttpReply {
 uint8_t *data;
 size_t size, capacity, body_limit;
} HttpReply;
typedef enum http_reply_status : uint8_t { http_reply_ok = 0, reply_bad_arg, reply_body_limit, reply_nomem } http_reply_status;
[[nodiscard]] HttpReply *reply_create(size_t body_limit);
http_reply_status reply_append_sized(HttpReply *response, const void *data, size_t size, size_t hint);
strview reply_text(const HttpReply *response);
static inline const uint8_t *reply_data(const HttpReply *response) { return response->data; }
static inline size_t reply_size(const HttpReply *response) { return response->size; }
void reply_free(HttpReply *response);
