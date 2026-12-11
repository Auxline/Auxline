// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/media.h"
#include <yyjson.h>
#include <stddef.h>
#include <stdint.h>
static inline yyjson_doc *json_parse(strview text) {
 if(!text.size) return nullptr;
 return yyjson_read_opts((char *)text.data, text.size, YYJSON_READ_ALLOW_BOM, nullptr, nullptr);
}
static inline strview json_text(const yyjson_val *value) { return yyjson_is_str(value) ? (strview){yyjson_get_str(value), yyjson_get_len(value)} : (strview){}; }
static inline strview json_field(const yyjson_val *value, const char *key) { return json_text(yyjson_obj_get(value, key)); }
static inline bool json_string_view(yyjson_val *value, strview *result) {
 const strview text = json_text(value);
 if(!text.data) return false;
 *result = text;
 return true;
}
static inline bool json_uint(yyjson_val *value, uint64_t *result) {
 if(!yyjson_is_uint(value)) return false;
 *result = yyjson_get_uint(value);
 return true;
}
static inline bool json_integer(yyjson_val *value, int64_t minimum, int64_t maximum, int64_t *result) {
 int64_t number;
 if(yyjson_is_uint(value)) {
  const uint64_t unsigned_number = yyjson_get_uint(value);
  if(unsigned_number > INT64_MAX) return false;
  number = (int64_t)unsigned_number;
 } else if(yyjson_is_sint(value)) {
  number = yyjson_get_sint(value);
 } else {
  return false;
 }
 if(number < minimum || number > maximum) return false;
 *result = number;
 return true;
}
