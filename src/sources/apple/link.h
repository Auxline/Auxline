// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "parser.h"
#include "internal/source-url.h"
#include <string.h>
static inline bool url_chars_ok(strview value) { return value.data && url_text_ok(value, false) && url_escapes_valid(value.data, value.size); }
static inline bool valid_id(strview id) {
 if(!id.size || id.size > 20 || id.data[0] == '0') return false;
 for(size_t index = 0; index < id.size; ++index) {
  if(id.data[index] < '0' || id.data[index] > '9') return false;
 }
 return true;
}
