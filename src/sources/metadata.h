// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/internal/source-url.h"
#include "../text.h"
static inline bool artwork_ok(strview url) {
 if(url.size <= 8 || url.size > 8192 || !text_starts(url, "https://") || !url_escapes_valid(url.data, url.size)) return false;
 for(size_t i = 8; i < url.size; ++i) {
  const unsigned char c = (unsigned char)url.data[i];
  if(c <= 32 || c == 127 || c == '#' || c == '\\') return false;
 }
 bool https;
 uint16_t port;
 return url_http_authority(url.data, url.size, &https, &port) && https && port == 443;
}
static inline bool artist_append(char *names, size_t capacity, size_t *used, strview name) {
 const strview sep = *used ? text_from(", ") : (strview){};
 if(sep.size > capacity - *used || name.size > capacity - *used - sep.size) return false;
 if(sep.size) memcpy(names + *used, sep.data, sep.size);
 memcpy(names + *used + sep.size, name.data, name.size);
 *used += sep.size + name.size;
 return true;
}
