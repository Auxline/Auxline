// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "wire.h"
#include "crypto.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
bool gateway_read_key(const yyjson_val *data, uint8_t *key) {
 const yyjson_val *array = yyjson_obj_get(data, "secret_key");
 if(yyjson_arr_size(array) != crypto_key_bytes) return false;
 uint8_t bytes[crypto_key_bytes];
 yyjson_arr_iter iterator = yyjson_arr_iter_with(array);
 for(size_t i = 0; i < sizeof(bytes); ++i) {
  uint64_t byte;
  if(!gateway_unsigned(yyjson_arr_iter_next(&iterator), UINT8_MAX, &byte)) return false;
  bytes[i] = (uint8_t)byte;
 }
 memcpy(key, bytes, sizeof(bytes));
 return true;
}
yyjson_doc *json_parse_gw(const uint8_t *bytes, size_t length) {
 yyjson_doc *doc = yyjson_read((const char *)bytes, length, 0);
 yyjson_val *root = yyjson_doc_get_root(doc);
 if(yyjson_is_obj(root)) return doc;
 yyjson_doc_free(doc);
 return nullptr;
}
bool gateway_snowflake(const char *input, size_t length, uint64_t *output) {
 if(!length || length > 20 || input[0] == '0') return false;
 uint64_t value;
 if(!ascii_uint(input, length, 10, UINT64_MAX, &value)) return false;
 if(output) *output = value;
 return true;
}
bool gateway_unsigned(const yyjson_val *value, uint64_t maximum, uint64_t *output) {
 uint64_t number;
 if(yyjson_is_uint(value)) {
  number = yyjson_get_uint(value);
 } else if(yyjson_is_sint(value)) {
  const int64_t signed_number = yyjson_get_sint(value);
  if(signed_number < 0) return false;
  number = (uint64_t)signed_number;
 } else {
  return false;
 }
 if(number > maximum) return false;
 if(output) *output = number;
 return true;
}
bool uint_field(const yyjson_val *object, const char *name, uint64_t maximum, uint64_t *output) { return gateway_unsigned(yyjson_obj_get(object, name), maximum, output); }
bool heartbeat_interval(const yyjson_val *value, int *output) {
 if(!yyjson_is_num(value)) return false;
 const double interval = yyjson_get_num(value);
 if(!isfinite(interval) || interval < 1000 || interval > 120'000) return false;
 *output = (int)interval;
 return true;
}
