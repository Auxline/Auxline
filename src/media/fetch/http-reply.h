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
 size_t progress;
 size_t body_limit;
 size_t redirect_drop_limit;
 size_t redirect_discarded;
 long status;
 bool initial;
 bool range_seen;
 httprange range;
 bool length_seen;
 uint64_t content_length;
 char *location;
 size_t location_len;
 bool headers_done;
 bool body_exceeded;
} httpresp;
void clear_location(httpresp *response);
void media_release_body(httpresp *response);
void http_media_reset(httpresp *response, size_t range_limit, bool initial, size_t redirect_drop_limit);
bool media_read_head(httpresp *response, const webcurl_http_head *head);
iorc media_write_body(httpresp *response, webcurl_bytes body);
