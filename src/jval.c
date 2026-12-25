// SPDX-License-Identifier: Apache-2.0
#include "jval.h"
#include "protocol/writer.h"
#include <stdlib.h>
#ifdef __AVX2__
#include <immintrin.h>
#endif
typedef struct {
 char *p, *end;
 jval *next;
 bool bad;
} parser;
[[gnu::always_inline]] static inline void skip(parser *x) {
 if(*x->p > ' ') return;
 while(*x->p == ' ' || *x->p == '\n' || *x->p == '\t' || *x->p == '\r') ++x->p;
}
[[gnu::always_inline]] static inline jval *node(parser *x, jtag tag) {
 jval *v = x->next++;
 v->tag = tag;
 return v;
}
static uint32_t hex4(const char *p) {
 uint32_t v = 0;
 for(int i = 0; i < 4; ++i) v = v << 4 | (uint32_t)asciihex((unsigned char)p[i]);
 return v;
}
char *utf8(char *out, uint32_t cp) {
 if(cp < 0x80) *out++ = (char)cp;
 else if(cp < 0x800) *out++ = (char)(0xc0 | cp >> 6), *out++ = (char)(0x80 | (cp & 63));
 else if(cp < 0x10000) *out++ = (char)(0xe0 | cp >> 12), *out++ = (char)(0x80 | (cp >> 6 & 63)), *out++ = (char)(0x80 | (cp & 63));
 else *out++ = (char)(0xf0 | cp >> 18), *out++ = (char)(0x80 | (cp >> 12 & 63)), *out++ = (char)(0x80 | (cp >> 6 & 63)), *out++ = (char)(0x80 | (cp & 63));
 return out;
}
static size_t unescape(char *start, size_t len) {
 char *p = start, *out = start, *end = start + len;
 while(p < end) {
  const char c = *p++;
  if(c != '\\') {
   *out++ = c;
   continue;
  }
  const char e = *p++;
  switch(e) {
  case 'n': *out++ = '\n'; break;
  case 't': *out++ = '\t'; break;
  case 'r': *out++ = '\r'; break;
  case 'b': *out++ = '\b'; break;
  case 'f': *out++ = '\f'; break;
  case 'u': {
   uint32_t cp = hex4(p);
   p += 4;
   if(cp >= 0xd800 && cp < 0xdc00 && p[0] == '\\' && p[1] == 'u') cp = 0x10000 + ((cp - 0xd800) << 10) + (hex4(p + 2) - 0xdc00), p += 6;
   out = utf8(out, cp >> 11 == 27 ? 0xfffd : cp);
   break;
  }
  default: *out++ = e; break;
  }
 }
 *out = 0;
 return (size_t)(out - start);
}
void jraw(const jval *value) {
 jval *v = (jval *)(uintptr_t)value;
 const size_t len = unescape((char *)(uintptr_t)v->s, v->tag >> 8 & 0xffffff);
 v->tag = (v->tag & ~0xffffff10ULL) | len << 8;
}
[[gnu::always_inline]] static inline char *string(parser *x, size_t *len) {
 char *start = ++x->p, *p = start;
 bool raw = false;
 for(;;) {
  for(int i = 0; i < 2; ++i) {
   uint64_t word;
   memcpy(&word, p, 8);
   const uint64_t quote = word ^ 0x2222222222222222ULL, slash = word ^ 0x5c5c5c5c5c5c5c5cULL;
   const uint64_t hit = (((quote - 0x0101010101010101ULL) & ~quote) | ((slash - 0x0101010101010101ULL) & ~slash)) & 0x8080808080808080ULL;
   if(hit) {
    p += __builtin_ctzll(hit) / 8;
    goto found;
   }
   p += 8;
  }
#ifdef __AVX2__
  {
   const __m256i quote = _mm256_set1_epi8('"'), slash = _mm256_set1_epi8('\\');
   for(;;) {
    const __m256i word = _mm256_loadu_si256((const __m256i *)p);
    const unsigned hit = (unsigned)_mm256_movemask_epi8(_mm256_or_si256(_mm256_cmpeq_epi8(word, quote), _mm256_cmpeq_epi8(word, slash)));
    if(hit) {
     p += __builtin_ctz(hit);
     break;
    }
    p += 32;
   }
  }
#else
  continue;
#endif
 found:
  if(*p == '"') break;
  raw = true, p += 2;
 }
 *len = (size_t)(p - start) | (raw ? 1ULL << 63 : 0), *p = 0, x->p = p + 1;
 return start;
}
[[gnu::always_inline]] static inline jval *number(parser *x) {
 char *start = x->p, *p = start + (*start == '-');
 while(*p >= '0' && *p <= '9') ++p;
 jtag tag = *start == '-' ? jsint : juint;
 if(*p == '.' || *p == 'e' || *p == 'E') {
  tag = jreal, ++p;
  while((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' || *p == '-' || *p == '+') ++p;
 }
 x->p = p;
 jval *v = node(x, tag);
 v->s = start, v->tag |= 16 | (uint64_t)(p - start) << 8;
 return v;
}
static jval *value(parser *x);
static jval *nest(parser *x, jtag tag) {
 jval *v = node(x, tag), *last = nullptr;
 size_t count = 0;
 v->u = 0, ++x->p, skip(x);
 if(*x->p == '}' || *x->p == ']') return ++x->p, v;
 for(;;) {
  jval *at = x->next;
  if(tag == jobj) {
   skip(x);
   size_t len;
   char *s = string(x, &len);
   if(len >> 63) len = unescape(s, len & ~(1ULL << 63));
   node(x, jstr);
   at->s = s, at->tag |= (uint64_t)len << 8;
   skip(x), ++x->p;
  }
  if(last) last->tag |= (uint64_t)(at - last) << 32;
  else v->u = (uint64_t)(at - v);
  last = value(x), ++count;
  skip(x);
  if(*x->p++ != ',') return v->tag |= count << 8, v;
 }
}
static jval *value(parser *x) {
 skip(x);
 if(x->p >= x->end) return x->bad = true, nullptr;
 switch(*x->p) {
 case '{': return nest(x, jobj);
 case '[': return nest(x, jarr);
 case '"': {
  size_t len;
  char *s = string(x, &len);
  jval *v = node(x, jstr);
  v->s = s, v->tag |= (len >> 63 ? 16 : 0) | (uint64_t)(len & 0xffffff) << 8;
  return v;
 }
 case 't': return x->p += 4, node(x, jtrue);
 case 'f': return x->p += 5, node(x, jfalse);
 case 'n': return x->p += 4, node(x, jnull);
 default: return (*x->p == '-' || (*x->p >= '0' && *x->p <= '9')) ? number(x) : (x->bad = true, nullptr);
 }
}
static jdoc *parse(jdoc *doc, char *buf, size_t size, bool own) {
 memset(buf + size, '"', 64);
 doc->buf = own ? buf : nullptr;
 doc->arena = (jval *)(doc + 1);
 parser x = {buf, buf + size, doc->arena, false};
 doc->root = value(&x);
 return x.bad ? jfree(doc), nullptr : doc;
}
jdoc *jparseown(char *buf, size_t size, size_t cap) {
 if(cap < size + 64) buf = realloc(buf, size + 64);
 return parse(malloc(sizeof(jdoc) + (size / 2 + 2) * sizeof(jval)), buf, size, true);
}
jdoc *jparsein(char *buf, size_t size) { return parse(malloc(sizeof(jdoc) + (size / 2 + 2) * sizeof(jval)), buf, size, false); }
jdoc *jparse(const char *text, size_t size) {
 jdoc *doc = malloc(sizeof(*doc) + (size / 2 + 2) * sizeof(jval) + size + 64);
 char *buf = (char *)(doc + 1) + (size / 2 + 2) * sizeof(jval);
 memcpy(buf, text, size);
 return parse(doc, buf, size, false);
}
void jfree(jdoc *doc) {
 if(!doc) return;
 free(doc->buf), free(doc);
}
static void write(json *b, const jval *v) {
 const jtag tag = (jtag)(v->tag & 15);
 const char *comma = "";
 if(tag == jstr) quote(b, (strview){jstrv(v), jlen(v)});
 else if(tag >= jarr) {
  add(b, tag == jobj ? "{" : "[");
  for(const jval *child = jfirst(v); child; child = jnext(child + (tag == jobj)), comma = ",") {
   add(b, "%s", comma);
   write(b, child);
   if(tag == jobj) add(b, ":"), write(b, child + 1);
  }
  add(b, tag == jobj ? "}" : "]");
 } else if(tag >= juint) raw(b, (strview){v->s, jlen(v)});
 else add(b, "%s", tag == jnull ? "null" : yes(tag == jtrue));
}
char *jwrite(const jval *value, size_t *size) {
 json b = {};
 write(&b, value);
 add(&b, "");
 if(size) *size = b.size;
 return b.data;
}
