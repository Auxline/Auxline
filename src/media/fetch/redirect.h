// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../http/outbound-policy.h"
#include "../internal/media-input.h"
#include "text.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
static bool http_redirect_status(long status) { return status == 301 || status == 302 || status == 303 || status == 307 || status == 308; }
typedef struct redirects {
 strview targets[6];
 size_t count;
} redirects;
static inline bool save_url(redirects *history, const outbound_url *url) {
 if(history->count == _Countof(history->targets) || url->value_length > url_max_bytes) return false;
 char *copy = malloc(url->value_length);
 if(!copy) return false;
 memcpy(copy, url->value, url->value_length);
 history->targets[history->count++] = (strview){copy, url->value_length};
 return true;
}
static inline void free_urls(redirects *history) {
 for(size_t i = 0; i < history->count; ++i) free((void *)history->targets[i].data);
}
static inline iorc next_url(redirects *history, const outbound_url *base, const char *location, size_t length, outbound_url *next, bool (*reject)(const outbound_url *)) {
 if(!length || history->count == _Countof(history->targets) || !resolve_redirect(base->value, base->value_length, location, length, next) || (reject && reject(next)))
  return io_no_source;
 const strview value = {next->value, next->value_length};
 for(size_t i = 0; i < history->count; ++i)
  if(text_equal(history->targets[i], value)) return io_no_source;
 return save_url(history, next) ? io_ok : io_oom;
}
