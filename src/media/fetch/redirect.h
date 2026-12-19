// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../http/outbound-policy.h"
#include "../internal/media-input.h"
#include <stddef.h>
static bool http_redirect_status(long status) { return status == 301 || status == 302 || status == 303 || status == 307 || status == 308; }
static inline iorc next_url(size_t *hops, const outbound_url *base, const char *location, size_t length, outbound_url *next, bool (*reject)(const outbound_url *)) {
 return ++*hops <= 5 && resolve_redirect(base->value, base->value_length, location, length, next) && !(reject && reject(next)) ? io_ok : io_no_source;
}
