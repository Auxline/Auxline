// SPDX-License-Identifier: Apache-2.0
#include "json-check.h"
#include "text.h"
#include <stddefer.h>
#include <stdckdint.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
struct json_key {
 const char *data;
 size_t length;
 uint64_t hash;
};
static int compare_keys(const void *left, const void *right) {
 const struct json_key *first = left;
 const struct json_key *second = right;
 if(first->hash != second->hash) return first->hash < second->hash ? -1 : 1;
 if(first->length != second->length) return first->length < second->length ? -1 : 1;
 if(!first->length) return 0;
 return memcmp(first->data, second->data, first->length);
}
static bool check_keys(const yyjson_val *value, struct json_key *local_keys) {
 const size_t count = yyjson_obj_size(value);
 const bool large = count > 16;
 size_t keys_size;
 if(ckd_mul(&keys_size, count, sizeof(struct json_key))) return false;
 struct json_key *keys = large ? malloc(keys_size) : local_keys;
 if(!keys) return false;
 defer if(large) free(keys);
 yyjson_obj_iter iterator = yyjson_obj_iter_with(value);
 yyjson_val *key;
 size_t index = 0;
 while((key = yyjson_obj_iter_next(&iterator))) {
  const char *data = yyjson_get_str(key);
  const size_t length = yyjson_get_len(key);
  const struct json_key item = {data, length, large ? text_hash((strview){data, length}) : 0};
  size_t slot = index++;
  for(; !large && slot && compare_keys(&keys[slot - 1], &item) > 0; --slot) keys[slot] = keys[slot - 1];
  keys[slot] = item;
 }
 if(large) qsort(keys, count, sizeof(*keys), compare_keys);
 for(size_t i = 1; i < count; ++i)
  if(!compare_keys(&keys[i - 1], &keys[i])) return false;
 return true;
}
static bool check_json(const yyjson_val *value, size_t remaining, struct json_key *local_keys) {
 if(yyjson_is_obj(value)) {
  if(!remaining || !check_keys(value, local_keys)) return false;
  yyjson_obj_iter iterator = yyjson_obj_iter_with(value);
  yyjson_val *key;
  while((key = yyjson_obj_iter_next(&iterator))) {
   const yyjson_val *child = yyjson_obj_iter_get_val(key);
   if(!child || !check_json(child, remaining - 1U, local_keys)) return false;
  }
 } else if(yyjson_is_arr(value)) {
  if(!remaining) return false;
  yyjson_arr_iter iterator = yyjson_arr_iter_with(value);
  yyjson_val *child;
  while((child = yyjson_arr_iter_next(&iterator))) {
   if(!check_json(child, remaining - 1U, local_keys)) return false;
  }
 }
 return true;
}
bool json_unique(const yyjson_val *value, size_t depth) {
 struct json_key keys[16];
 return check_json(value, depth, keys);
}
