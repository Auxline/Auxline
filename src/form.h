// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
static inline bool urldecode(strview in, char *out, size_t cap, size_t *size, bool plus) {
 size_t n = 0;
 for(size_t i = 0; i < in.size; ++i) {
  uint64_t c = (unsigned char)in.data[i];
  if(plus && c == '+') c = ' ';
  if(c == '%') {
   if(in.size - i < 3 || !asciiuint(in.data + i + 1, 2, 16, 255, &c)) return false;
   i += 2;
  }
  if(n == cap) return false;
  out[n++] = (char)c;
 }
 *size = n;
 return true;
}
static inline strview param(strview query, const char *name) {
 while(query.size) {
  strview value = textsplit(&query, '&');
  if(textis(textsplit(&value, '='), name)) return value;
 }
 return (strview){};
}
