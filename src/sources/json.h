// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "webcurl.h"
#include <stdlib.h>
#include "jval.h"
static inline jdoc *jsonparse(strview text) { return jparse(text.data, text.size); }
static inline jdoc *jsonbody(httpreply *r) {
 jdoc *doc = jparseown((char *)r->data, r->size, r->cap);
 *r = (httpreply){};
 return doc;
}
static inline jdoc *jsontake(httpreply *r) {
 jdoc *doc = r ? jsonbody(r) : nullptr;
 free(r);
 return doc;
}
static inline strview jsontext(const jval *value) { return (strview){jstrv(value), jlen(value)}; }
static inline strview jsonfield(const jval *value, const char *key) { return jsontext(jget(value, key)); }
static inline int64_t jsonint(const jval *value, const char *key) { return jintv(jget(value, key)); }
static inline jval *jsonat(jval *value, size_t count, const char *const *path) {
 for(size_t i = 0; i < count; ++i) value = jget(value, path[i]);
 return value;
}
#define dig(value, ...) jsonat((value), _Countof(((const char *const[]){__VA_ARGS__})), (const char *const[]){__VA_ARGS__})
