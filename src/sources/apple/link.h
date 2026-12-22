// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "parser.h"
#include "internal/source-url.h"
static inline bool url_chars_ok(strview value) { return value.data && url_text_ok(value, false) && url_escapes_valid(value.data, value.size); }
static inline bool valid_id(strview id) {
 if(!id.size) return false;
 for(size_t index = 0; index < id.size; ++index) {
  if(!ascii_digit((unsigned char)id.data[index])) return false;
 }
 return true;
}
