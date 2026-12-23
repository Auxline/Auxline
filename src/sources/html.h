// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
[[nodiscard]] static inline const char *htmlfind(strview text, const char *needle) { return memmem(text.data, text.size, needle, strlen(needle)); }
static inline strview after(strview text, const char *mark) {
 const char *at = htmlfind(text, mark);
 if(!at) return (strview){};
 at += strlen(mark);
 return (strview){at, text.size - (size_t)(at - text.data)};
}
static inline strview between(strview text, const char *open, const char *close) {
 const strview rest = after(text, open);
 const char *end = htmlfind(rest, close);
 return end ? (strview){rest.data, (size_t)(end - rest.data)} : (strview){};
}
static inline strview htmldecode(strview in, char *out, size_t cap) {
 static const struct {
  const char *name;
  char code;
 } names[] = {{"amp", '&'}, {"quot", '"'}, {"apos", '\''}, {"lt", '<'}, {"gt", '>'}, {"nbsp", ' '}};
 size_t n = 0;
 for(size_t i = 0; i < in.size && n + 4 < cap; ++i) {
  const char *end = in.data[i] == '&' ? memchr(in.data + i, ';', in.size - i < 12 ? in.size - i : 12) : nullptr;
  uint64_t code = 0;
  if(end) {
   strview name = {in.data + i + 1, (size_t)(end - in.data) - i - 1};
   for(size_t k = 0; k < _Countof(names); ++k)
    if(textis(name, names[k].name)) code = (uint64_t)names[k].code;
   if(texttake(&name, "#")) {
    const bool hex = takeci(&name, "x");
    asciiuint(name.data, name.size, hex ? 16 : 10, 0x10ffff, &code);
   }
  }
  if(!code) {
   out[n++] = in.data[i];
   continue;
  }
  i = (size_t)(end - in.data);
  const int more = code < 0x80 ? 0 : code < 0x800 ? 1 : code < 0x10000 ? 2 : 3;
  out[n++] = (char)(more ? (0xff00 >> (more + 1) & 0xff) | code >> more * 6 : code);
  for(int k = more - 1; k >= 0; --k) out[n++] = (char)(0x80 | (code >> k * 6 & 63));
 }
 return (strview){out, n};
}
