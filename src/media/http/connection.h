// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "webcurl.h"
typedef struct web_transfer web_transfer;
typedef struct media_web_check {
 webcurl_result (*callback)(const void *context);
 const void *context;
} media_web_check;
webcurl_result web_check_deadline(const media_web_check *check, int64_t deadline);
[[nodiscard]] struct ssl_ctx_st *web_tls_context(void);
webcurl_result web_transfer_open(const webcurl_url *url, const webcurl_request *request, bool allow_icy, uint64_t body_limit, const media_web_check *check, int64_t connect_by,
                                 bool *busy, web_transfer **out);
void web_transfer_free(web_transfer *transfer);
bool web_take_slot(web_transfer *transfer);
void web_transfer_finish(web_transfer *transfer);
bool web_reusable(const web_transfer *transfer);
webcurl_result web_transfer_restart(web_transfer *transfer, const webcurl_request *request, const media_web_check *check, int64_t deadline, bool *busy);
webcurl_result web_transfer_step(web_transfer *transfer, const media_web_check *check, int64_t deadline, webcurl_bytes *body);
const webcurl_http_head *web_transfer_head(const web_transfer *transfer);
