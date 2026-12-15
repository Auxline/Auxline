// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "json.h"
#include "crypto.h"
#include "gateway-limits.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
static bool json_depth_ok(const uint8_t *bytes, size_t length) {
 if(!length) return true;
 if(memchr(bytes, 0, length)) return false;
 size_t depth = 0;
 bool string = false;
 for(size_t i = 0; i < length; ++i) {
  const uint8_t c = bytes[i];
  if(c == '"') string = !string;
  else if(string) {
   if(c == '\\' && ++i == length) return false;
  } else if(c == '{' || c == '[') {
   if(++depth > 32) return false;
  } else if(c == '}' || c == ']') {
   if(!depth) return false;
   --depth;
  }
 }
 return !string && !depth;
}
static bool json_keys_unique(yyjson_val *object, const char *const *fields, size_t field_count) {
 if(!yyjson_is_obj(object)) return true;
 uint32_t seen = 0;
 yyjson_obj_iter iterator = yyjson_obj_iter_with(object);
 yyjson_val *key;
 while((key = yyjson_obj_iter_next(&iterator))) {
  for(size_t field_index = 0; field_index < field_count && fields[field_index]; ++field_index) {
   if(!yyjson_equals_str(key, fields[field_index])) continue;
   const uint32_t bit = UINT32_C(1) << (unsigned)field_index;
   if((seen & bit)) return false;
   seen |= bit;
   break;
  }
 }
 return true;
}
static bool transport_fields_unique(yyjson_val *root) {
 static const char *const root_fields[] = {"op", "seq", "d"};
 static const char *const fields[25][4] = {
 [2] = {"ssrc", "ip", "port", "modes"},
 [4] = {"mode", "dave_protocol_version", "secret_key"},
 [5] = {"ssrc", "speaking", "user_id"},
 [6] = {"t"},
 [8] = {"heartbeat_interval", "v"},
 [11] = {"user_ids"},
 [12] = {"user_id"},
 [13] = {"user_id"},
 [21] = {"transition_id", "protocol_version"},
 [22] = {"transition_id"},
 [24] = {"transition_id", "protocol_version", "epoch"},
 };
 if(!json_keys_unique(root, root_fields, _Countof(root_fields))) return false;
 uint64_t opcode;
 return !uint_field(root, "op", _Countof(fields) - 1, &opcode) || !fields[opcode][0] || json_keys_unique(yyjson_obj_get(root, "d"), fields[opcode], _Countof(fields[0]));
}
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
 if(!length || length > gateway_msg_max || !json_depth_ok(bytes, length)) return nullptr;
 yyjson_doc *doc = yyjson_read((const char *)bytes, length, 0);
 yyjson_val *root = yyjson_doc_get_root(doc);
 if(yyjson_is_obj(root) && transport_fields_unique(root)) return doc;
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
