// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "webcurl.h"
typedef struct web_transfer web_transfer;
typedef struct media_web_check {
 webcurl_result (*callback)(const void *context);
 const void *context;
} media_web_check;
webcurl_result webdeadline(const media_web_check *check, int64_t deadline);
[[nodiscard]] struct ssl_ctx_st *web_tls_context(void);
webcurl_result xferopen(const webcurl_url *url, const webcurl_request *request, bool allow_icy, const media_web_check *check, int64_t connect_by, web_transfer **out);
void xferfree(web_transfer *transfer);
void xferdone(web_transfer *transfer);
bool web_reusable(const web_transfer *transfer);
[[nodiscard]] web_transfer *xfertake(const webcurl_url *url);
void xferpark(web_transfer *transfer);
webcurl_result xferretry(web_transfer *transfer, const webcurl_request *request, const media_web_check *check, int64_t deadline);
webcurl_result xferstep(web_transfer *transfer, const media_web_check *check, int64_t deadline, webcurl_bytes *body);
const webcurl_http_head *xferhead(const web_transfer *transfer);
