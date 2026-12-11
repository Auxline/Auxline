// SPDX-License-Identifier: Apache-2.0
#pragma once
#define browser_user_agent "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/150.0.0.0 Safari/537.36"
#include "http/response.h"
#include "http/connection.h"
#include "../media/media.h"
#include <stddef.h>
#include <stdint.h>
typedef enum fetch_method { fetch_get = 0, fetch_post = 1 } fetch_method;
typedef bool (*cancel_check)(void *context);
typedef struct fetch_session {
 web_transfer *transfer;
 char host[url_host_max + 1U];
 size_t response_limit;
} fetch_session;
typedef struct sources_html_part {
 const char *open;
 const char *close;
} sources_html_part;
typedef struct fetch_request {
 strview url;
 strview allowed_host;
 strview user_agent;
 const strview *headers;
 size_t header_count;
 strview body;
 size_t response_limit;
 uint32_t timeout_ms;
 uint32_t connect_timeout_ms;
 fetch_method method;
 cancel_check is_cancelled;
 void *cancel_context;
 char *redirect_location;
 size_t redirect_capacity;
 char *retry_after;
 size_t retry_after_capacity;
 fetch_session *session;
 const sources_html_part *html_parts;
 size_t html_part_count;
 bool (*body_enough)(void *context, strview prefix);
 void *body_context;
} fetch_request;
bool url_append_encoded(char *output, size_t capacity, size_t *length, strview input);
bool http_initialize(void);
void fetch_close(fetch_session *session);
media_result sources_fetch(const fetch_request *request, HttpReply **body, long *http_status, media_error_view *error);
