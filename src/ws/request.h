// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include "server.h"
#include "webcurl.h"
typedef struct ws_req_text {
 char path[4096U + 1U];
 const char *query;
 size_t path_length;
 size_t query_length;
} ws_req_text;
static inline bool ws_name_equal(webcurl_bytes left, const char *right, size_t right_length) {
 return left.data != nullptr && left.len == right_length && ascii_eq(left.data, right, right_length);
}
bool req_text_init(const webcurl_http_head *head, ws_req_text *text);
void ws_req_view(ws_req *request, const webcurl_http_head *head, const ws_req_text *text, const uint8_t *body, size_t body_length);
