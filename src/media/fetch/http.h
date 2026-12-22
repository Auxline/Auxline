// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include "http/connection.h"
#include "http/policy.h"
#include "internal/input.h"
#include <string.h>
static inline webcurl_bytes http_text(const char *text) { return (webcurl_bytes){(const uint8_t *)text, strlen(text)}; }
static inline bool http_field_is(webcurl_bytes field, const char *expected) { return field.len == strlen(expected) && ascii_eq(field.data, expected, field.len); }
static inline iorc http_prepare(const outbound_url *target, webcurl_url *url, char *host, size_t cap, size_t *length) {
 const webcurl_bytes text = {(const uint8_t *)target->value, target->value_length};
 if(!webcurl_url_parse(text, url)) return io_no_source;
 return webcurl_url_authority(url, host, cap, length) == wc_ok ? io_ok : io_failure;
}
static inline int64_t http_deadline(int64_t delay) { return webcurl_now_ms() + delay; }
static inline webcurl_result http_checked(iorc status) { return status == io_ok ? wc_ok : status == io_timeout ? wc_timeout : wc_invalid; }
static inline iorc http_xfer_error(iorc status, webcurl_result result) {
 if(status != io_ok) return status;
 return result == wc_timeout ? io_timeout : result == wc_nomem ? io_oom : io_failure;
}
static inline void http_close(web_transfer **transfer) {
 xferpark(*transfer);
 *transfer = nullptr;
}
static inline bool http_reuse(web_transfer **transfer, const webcurl_url *url) {
 http_close(transfer);
 *transfer = xfertake(url);
 return *transfer != nullptr;
}
static inline void http_complete(web_transfer **transfer) {
 if(web_reusable(*transfer)) xferdone(*transfer);
 else http_close(transfer);
}
