// SPDX-License-Identifier: Apache-2.0
#pragma once
#define browserua "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/150.0.0.0 Safari/537.36"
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
} fetch_session;
typedef struct htmlpart {
 const char *open;
 const char *close;
} htmlpart;
typedef struct fetch_request {
 strview url;
 strview user_agent;
 const strview *headers;
 size_t header_count;
 strview body;
 uint32_t timeout_ms;
 uint32_t connect_ms;
 fetch_method method;
 cancel_check is_cancelled;
 void *cancel_context;
 char *redirurl;
 size_t redirmax;
 char *retry_after;
 size_t retryslot;
 fetch_session *session;
 const htmlpart *html_parts;
 size_t html_part_count;
 bool (*body_enough)(void *context, strview prefix);
 void *body_context;
} fetch_request;
bool urlencode(char *output, size_t capacity, size_t *length, strview input);
bool http_init(void);
void fetch_close(fetch_session *session);
media_result sources_fetch(const fetch_request *request, httpreply **body, long *http_status, media_error_view *error);
