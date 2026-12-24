// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
typedef enum : uint8_t { jnull, jfalse, jtrue, juint, jsint, jreal, jstr, jarr, jobj } jtag;
typedef struct jval {
 uint64_t tag;
 union {
  uint64_t u;
  const char *s;
 };
} jval;
typedef struct jdoc {
 jval *root, *arena;
 char *buf;
} jdoc;
[[nodiscard]] jdoc *jparse(const char *text, size_t size);
[[nodiscard]] jdoc *jparseown(char *buf, size_t size, size_t cap);
[[nodiscard]] jdoc *jparsein(char *buf, size_t size);
void jfree(jdoc *doc);
[[nodiscard]] char *jwrite(const jval *value, size_t *size);
void jraw(const jval *v);
double jrawnum(const jval *v);
static inline jval *jroot(const jdoc *doc) { return doc ? doc->root : nullptr; }
static inline jtag jkind(const jval *v) { return v ? (jtag)(v->tag & 15) : jnull; }
static inline size_t jlen(const jval *v) {
 if(v && (v->tag & 16) && (v->tag & 15) == jstr) jraw(v);
 return v ? (size_t)(v->tag >> 8 & 0xffffff) : 0;
}
static inline bool jisnull(const jval *v) { return v && (v->tag & 15) == jnull; }
static inline bool jisbool(const jval *v) { return v && ((v->tag & 15) == jfalse || (v->tag & 15) == jtrue); }
static inline bool jistrue(const jval *v) { return v && (v->tag & 15) == jtrue; }
static inline bool jisfalse(const jval *v) { return v && (v->tag & 15) == jfalse; }
static inline bool jisuint(const jval *v) { return v && (v->tag & 15) == juint; }
static inline bool jisint(const jval *v) { return v && ((v->tag & 15) == juint || (v->tag & 15) == jsint); }
static inline bool jisnum(const jval *v) { return v && (v->tag & 15) >= juint && (v->tag & 15) <= jreal; }
static inline bool jisstr(const jval *v) { return v && (v->tag & 15) == jstr; }
static inline bool jisarr(const jval *v) { return v && (v->tag & 15) == jarr; }
static inline bool jisobj(const jval *v) { return v && (v->tag & 15) == jobj; }
static inline uint64_t juintv(const jval *v) {
 if(!jisuint(v)) return 0;
 uint64_t n = 0;
 for(size_t i = 0; i < (v->tag >> 8 & 0xffffff); ++i) n = n * 10 + (uint64_t)(v->s[i] - '0');
 return n;
}
static inline int64_t jintv(const jval *v) {
 if(!jisint(v)) return 0;
 const bool neg = v->s[0] == '-';
 uint64_t n = 0;
 for(size_t i = neg; i < (v->tag >> 8 & 0xffffff); ++i) n = n * 10 + (uint64_t)(v->s[i] - '0');
 return (int64_t)(neg ? 0 - n : n);
}
static inline int jinti(const jval *v) { return (int)jintv(v); }
static inline double jnum(const jval *v) { return jisnum(v) ? jrawnum(v) : 0; }
static inline const char *jstrv(const jval *v) {
 if(jisstr(v) && v->tag & 16) jraw(v);
 return jisstr(v) ? v->s : nullptr;
}
static inline size_t jarrsize(const jval *v) { return jisarr(v) ? jlen(v) : 0; }
static inline size_t jobjsize(const jval *v) { return jisobj(v) ? jlen(v) : 0; }
static inline jval *jnext(const jval *v) { return v && v->tag >> 32 ? (jval *)((uintptr_t)v + (v->tag >> 32) * sizeof(jval)) : nullptr; }
static inline jval *jfirst(const jval *v) { return v && (v->tag & 15) >= jarr && v->u ? (jval *)((uintptr_t)v + v->u * sizeof(jval)) : nullptr; }
static inline jval *jlast(const jval *v) {
 jval *child = jfirst(v);
 if(!child) return nullptr;
 if(jisobj(v)) {
  while(jnext(child + 1)) child = jnext(child + 1);
  return child + 1;
 }
 while(jnext(child)) child = jnext(child);
 return child;
}
static inline jval *jarrat(const jval *v, size_t index) {
 jval *child = jfirst(v);
 while(child && index--) child = jnext(child);
 return child;
}
static inline jval *jget(const jval *v, const char *key) {
 if(!jisobj(v)) return nullptr;
 const size_t len = strlen(key);
 for(jval *child = jfirst(v); child; child = jnext(child + 1))
  if(jlen(child) == len && !memcmp(child->s, key, len)) return child + 1;
 return nullptr;
}
static inline bool jeq(const jval *a, const jval *b) { return jlen(a) == jlen(b) && !memcmp(a->s, b->s, jlen(a)); }
#define jarr_foreach(arr, idx, max, val) for((idx) = 0, (max) = jarrsize(arr), (val) = jfirst(arr); (idx) < (max); ++(idx), (val) = jnext(val))
#define jobj_foreach(obj, idx, max, key, val) \
 for((idx) = 0, (max) = jobjsize(obj), (key) = jfirst(obj), (val) = (key) ? (key) + 1 : nullptr; (idx) < (max); ++(idx), (key) = jnext(val), (val) = (key) ? (key) + 1 : nullptr)
