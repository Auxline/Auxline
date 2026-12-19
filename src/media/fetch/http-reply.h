// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "http-media.h"
#include "../http/outbound-policy.h"
#include "../http/response.h"
#include "webcurl.h"
typedef struct httprange {
 uint64_t first;
 uint64_t last;
 uint64_t total;
} httprange;
typedef struct httpresp {
 HttpReply *body;
 size_t body_limit;
 long status;
 bool initial;
 httprange range;
 uint64_t content_length;
 char *location;
 size_t location_len;
} httpresp;
iorc media_read_head(httpresp *response, const webcurl_http_head *head);
iorc media_write_body(httpresp *response, webcurl_bytes body);
