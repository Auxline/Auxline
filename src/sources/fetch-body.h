// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include "fetch.h"
#include <string.h>
static inline bool provider_cancelled(const fetch_request *request) { return request->is_cancelled && request->is_cancelled(request->cancel_context); }
static inline webcurl_result provider_op_check(const void *context) { return provider_cancelled(context) ? wc_invalid : wc_ok; }
static inline bool field_equals(webcurl_bytes value, const char *text) { return text_is_ci((strview){(const char *)value.data, value.len}, text); }
webcurl_result fetch_receive(const fetch_request *request, web_transfer *transfer, HttpReply *response, size_t limit, int64_t deadline, long *http_status, bool *fully_read);
