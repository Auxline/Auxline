// SPDX-License-Identifier: Apache-2.0
#include "wire.h"
#include "crypto.h"
static bool json_unsigned(const yyjson_val *value, uint64_t maximum, uint64_t *output) {
 if(!yyjson_is_uint(value) || yyjson_get_uint(value) > maximum) return false;
 *output = yyjson_get_uint(value);
 return true;
}
bool gateway_read_key(const yyjson_val *data, uint8_t *key) {
 const yyjson_val *array = yyjson_obj_get(data, "secret_key");
 if(yyjson_arr_size(array) != crypto_key_bytes) return false;
 yyjson_arr_iter iterator = yyjson_arr_iter_with(array);
 for(size_t i = 0; i < crypto_key_bytes; ++i) {
  uint64_t byte;
  if(!json_unsigned(yyjson_arr_iter_next(&iterator), UINT8_MAX, &byte)) return false;
  key[i] = (uint8_t)byte;
 }
 return true;
}
yyjson_doc *json_parse_gw(const uint8_t *bytes, size_t length) {
 yyjson_doc *doc = yyjson_read((const char *)bytes, length, 0);
 yyjson_val *root = yyjson_doc_get_root(doc);
 if(yyjson_is_obj(root)) return doc;
 yyjson_doc_free(doc);
 return nullptr;
}
bool uint_field(const yyjson_val *object, const char *name, uint64_t maximum, uint64_t *output) { return json_unsigned(yyjson_obj_get(object, name), maximum, output); }
