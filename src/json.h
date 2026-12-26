// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "net/net.h"
typedef struct json {
 char *data;
 uz size, cap;
} json;
static inline strview jsonview(const json *b) { return (strview){b->data, b->size}; }
static inline const char *yes(bool value) { return value ? "true" : "false"; }
void raw(json *b, strview text);
void quote(json *b, strview text);
void pair(json *b, const char *key, strview value);
[[gnu::format(printf, 2, 3)]] void add(json *b, const char *format, ...);
void trackenc(json *b, const trackref *track);
void puttrack(json *b, const trackref *track, strview encoded, bool options, strview userdata);
[[nodiscard]] trackref *trackdec(strview encoded);
typedef enum : u8 { jnull, jfalse, jtrue, juint, jsint, jreal, jstr, jarr, jobj } jtag;
typedef struct jval {
 u64 tag;
 union {
  u64 u;
  const char *s;
 };
} jval;
typedef struct jdoc {
 char *buf;
 jval root[];
} jdoc;
[[nodiscard]] jdoc *jparse(strview text);
[[nodiscard]] jdoc *jparseown(char *buf, uz size, uz cap);
void jfree(jdoc *doc);
[[nodiscard]] strview jwrite(const jval *value);
void jraw(const jval *v);
char *utf8(char *out, u32 cp);
static inline jval *jroot(const jdoc *doc) { return doc ? (jval *)(uptr)doc->root : nullptr; }
static inline uz jlen(const jval *v) {
 if(v && (v->tag & 16) && (v->tag & 15) == jstr) jraw(v);
 return v ? (uz)(v->tag >> 8 & 0xffffff) : 0;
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
static inline u64 juintv(const jval *v) {
 if(!jisuint(v)) return 0;
 u64 n= 0;
 for(uz i= 0; i < (v->tag >> 8 & 0xffffff); ++i) n= n * 10 + (u64)(v->s[i] - '0');
 return n;
}
static inline i64 jintv(const jval *v) {
 if(!jisint(v)) return 0;
 const bool neg= v->s[0] == '-';
 u64 n= 0;
 for(uz i= neg; i < (v->tag >> 8 & 0xffffff); ++i) n= n * 10 + (u64)(v->s[i] - '0');
 return (i64)(neg ? 0 - n : n);
}
static inline int jinti(const jval *v) { return (int)jintv(v); }
static inline double jnum(const jval *v) { return jisnum(v) ? strtod(v->s, nullptr) : 0; }
static inline const char *jstrv(const jval *v) {
 if(jisstr(v) && v->tag & 16) jraw(v);
 return jisstr(v) ? v->s : nullptr;
}
static inline uz jarrsize(const jval *v) { return jisarr(v) ? jlen(v) : 0; }
static inline jval *jnext(const jval *v) { return v && v->tag >> 32 ? (jval *)((uptr)v + (v->tag >> 32) * sizeof(jval)) : nullptr; }
static inline jval *jfirst(const jval *v) { return v && (v->tag & 15) >= jarr && v->u ? (jval *)((uptr)v + v->u * sizeof(jval)) : nullptr; }
static inline jval *jlast(const jval *v) {
 jval *child= jfirst(v);
 if(!child) return nullptr;
 if(jisobj(v)) {
  while(jnext(child + 1)) child= jnext(child + 1);
  return child + 1;
 }
 while(jnext(child)) child= jnext(child);
 return child;
}
static inline jval *jget(const jval *v, const char *key) {
 if(!jisobj(v)) return nullptr;
 const uz len= strlen(key);
 for(jval *child= jfirst(v); child; child= jnext(child + 1))
  if(jlen(child) == len && !memcmp(child->s, key, len)) return child + 1;
 return nullptr;
}
#define jarreach(arr, idx, max, val) for((idx)= 0, (max)= jarrsize(arr), (val)= jfirst(arr); (idx) < (max); ++(idx), (val)= jnext(val))
static inline jdoc *jsonbody(httpreply *r) {
 jdoc *doc= jparseown((char *)r->data, r->size, r->cap);
 *r= (httpreply){};
 return doc;
}
static inline jdoc *jsontake(httpreply *r) {
 jdoc *doc= r ? jsonbody(r) : nullptr;
 free(r);
 return doc;
}
static inline strview jsontext(const jval *value) { return jisstr(value) ? (strview){value->s, jlen(value)} : (strview){}; }
static inline strview jsonfield(const jval *value, const char *key) { return jsontext(jget(value, key)); }
static inline i64 jsonint(const jval *value, const char *key) { return jintv(jget(value, key)); }
static inline jval *jsonat(jval *value, uz count, const char *const *path) {
 for(uz i= 0; i < count; ++i) value= jget(value, path[i]);
 return value;
}
#define dig(value, ...) jsonat((value), countof(((const char *const[]){__VA_ARGS__})), (const char *const[]){__VA_ARGS__})
