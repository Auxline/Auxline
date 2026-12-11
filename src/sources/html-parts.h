// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "fetch.h"
typedef struct html_capture {
 size_t opening, closing, start;
 char *data;
 size_t used, capacity;
 bool found, done;
} html_capture;
typedef struct html_reader {
 const sources_html_part *parts;
 html_capture captures[2];
 size_t count, offset, limit;
} html_reader;
webcurl_result append_bytes(HttpReply *response, const void *data, size_t size);
webcurl_result html_read(html_reader *reader, HttpReply *response, webcurl_bytes chunk);
webcurl_result html_finish(html_reader *reader, HttpReply *response);
void html_clear(html_reader *reader);
