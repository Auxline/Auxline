// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include "../http/connection.h"
#include "../http/outbound-policy.h"
#include "../internal/media-input.h"
#include <stdckdint.h>
#include <string.h>
static inline webcurl_bytes http_text(const char *text) { return (webcurl_bytes){(const uint8_t *)text, strlen(text)}; }
static inline bool http_field_is(webcurl_bytes field, const char *expected) { return field.len == strlen(expected) && ascii_eq(field.data, expected, field.len); }
static inline bool http_field_fits(webcurl_field field) {
 size_t bytes;
 return !ckd_add(&bytes, field.name.len, field.value.len) && bytes <= 16UL * 1024UL - 4U;
}
static inline bool http_header_text(const char *value, size_t length) {
 if(!value || !length || length > url_max_bytes) return false;
 for(size_t index = 0; index < length; ++index) {
  const unsigned char character = (unsigned char)value[index];
  if(character < 32 || character == 127) return false;
 }
 return true;
}
static inline iorc http_prepare(const outbound_url *target, webcurl_url *url, char *host, size_t cap, size_t *length) {
 const webcurl_bytes text = {(const uint8_t *)target->value, target->value_length};
 if(!webcurl_url_parse(text, url) || url->port != target->port || url->tls != target->https) return io_no_source;
 return webcurl_url_authority(url, host, cap, length) == wc_ok ? io_ok : io_failure;
}
static inline bool http_deadline(int64_t delay, int64_t *until) {
 const int64_t now = webcurl_now_ms();
 return now >= 0 && !ckd_add(until, now, delay);
}
static inline bool http_media_deadlines(int64_t *connect_by, int64_t *deadline) {
 const int64_t now = webcurl_now_ms();
 return now >= 0 && !ckd_add(connect_by, now, 3000) && !ckd_add(deadline, now, 8000);
}
static inline webcurl_result http_checked(iorc status) { return status == io_ok ? wc_ok : status == io_timeout ? wc_timeout : wc_invalid; }
static inline iorc http_xfer_error(iorc status, webcurl_result result) {
 if(status != io_ok) return status;
 return result == wc_timeout ? io_timeout : result == wc_nomem ? io_oom : io_failure;
}
static inline void http_close(web_transfer **transfer) {
 web_transfer_free(*transfer);
 *transfer = nullptr;
}
static inline void http_complete(web_transfer **transfer, iorc status, webcurl_result result) {
 if(status == io_ok && result == wc_done && web_reusable(*transfer)) web_transfer_finish(*transfer);
 else http_close(transfer);
}
