// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "parser.h"
#include "internal/source-url.h"
#include <string.h>
static inline bool url_chars_ok(strview value) {
 if(!value.data || memchr(value.data, '\0', value.size)) return false;
 for(size_t index = 0; index < value.size; ++index) {
  const unsigned char character = (unsigned char)value.data[index];
  if(character <= 32 || character == 127 || character == '#' || character == '\\') return false;
 }
 return url_escapes_valid(value.data, value.size);
}
static inline bool valid_id(strview id) {
 if(!id.size || id.size > 20 || id.data[0] == '0') return false;
 for(size_t index = 0; index < id.size; ++index) {
  if(id.data[index] < '0' || id.data[index] > '9') return false;
 }
 return true;
}
