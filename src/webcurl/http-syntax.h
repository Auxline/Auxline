// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include "webcurl.h"
#include <string.h>
static inline bool http_token(webcurl_bytes v) {
 if(!v.data || !v.len) return false;
 for(size_t i = 0; i < v.len; ++i) {
  const uint8_t c = v.data[i];
  if(!ascii_alnum(c) && (!c || !strchr("!#$%&'*+-.^_`|~", c))) return false;
 }
 return true;
}
static inline bool http_value(webcurl_bytes v) {
 for(size_t i = 0; i < v.len; ++i)
  if((v.data[i] < 32 && v.data[i] != '\t') || v.data[i] == 127) return false;
 return true;
}
static inline webcurl_bytes http_trim_ows(webcurl_bytes v) {
 while(v.len && (v.data[0] == ' ' || v.data[0] == '\t')) {
  ++v.data;
  --v.len;
 }
 while(v.len && (v.data[v.len - 1] == ' ' || v.data[v.len - 1] == '\t')) --v.len;
 return v;
}
static inline webcurl_bytes http_next_item(webcurl_bytes *list) {
 const uint8_t *sep = memchr(list->data, ',', list->len);
 const size_t size = sep ? (size_t)(sep - list->data) : list->len;
 const webcurl_bytes item = http_trim_ows((webcurl_bytes){list->data, size});
 *list = sep ? (webcurl_bytes){sep + 1, list->len - size - 1} : (webcurl_bytes){};
 return item;
}
