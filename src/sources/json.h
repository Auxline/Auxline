// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "webcurl.h"
#include <yyjson.h>
static inline yyjson_doc *jsonparse(strview text) { return yyjson_read(text.data, text.size, YYJSON_READ_STOP_WHEN_DONE); }
static inline yyjson_doc *jsontake(httpreply *r) {
 yyjson_doc *doc = jsonparse(replytext(r));
 replyfree(r);
 return doc;
}
static inline strview jsontext(const yyjson_val *value) { return (strview){yyjson_get_str(value), yyjson_get_len(value)}; }
static inline strview jsonfield(const yyjson_val *value, const char *key) { return jsontext(yyjson_obj_get(value, key)); }
static inline int64_t jsonint(const yyjson_val *value, const char *key) { return yyjson_get_sint(yyjson_obj_get(value, key)); }
static inline yyjson_val *jsonat(yyjson_val *value, size_t count, const char *const *path) {
 for(size_t i = 0; i < count; ++i) value = yyjson_obj_get(value, path[i]);
 return value;
}
#define dig(value, ...) jsonat((value), _Countof(((const char *const[]){__VA_ARGS__})), (const char *const[]){__VA_ARGS__})
