// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include "../media/media.h"
#include <string.h>
[[nodiscard]] static inline const char *html_find(strview text, const char *needle) {
 const size_t size = strlen(needle);
 if(!text.data || !size) return nullptr;
 return memmem(text.data, text.size, needle, size);
}
static inline strview html_script_json(strview html, const char *opening) {
 const char *start = html_find(html, opening);
 if(!start) return (strview){};
 start += strlen(opening);
 const strview tail = {start, html.size - (size_t)(start - html.data)};
 const char *end = html_find(tail, "</script>");
 if(!end) return (strview){};
 while(end > start && (end[-1] == ' ' || end[-1] == '\n' || end[-1] == '\r' || end[-1] == '\t')) --end;
 if(end > start && end[-1] == ';') --end;
 return (strview){start, (size_t)(end - start)};
}
static inline strview html_decode(strview in, char *buffer, size_t capacity) {
 size_t used = 0;
 for(size_t i = 0; i < in.size; ++i) {
  unsigned char c = (unsigned char)in.data[i];
  if(c != '&') {
   if(used == capacity) return (strview){};
   buffer[used++] = (char)c;
   continue;
  }
  const size_t remaining = in.size - i - 1U;
  const size_t scan_length = remaining < 12 ? remaining : 12;
  const char *end = memchr(in.data + i + 1U, ';', scan_length);
  if(!end) {
   if(used == capacity) return (strview){};
   buffer[used++] = '&';
   continue;
  }
  strview entity = {in.data + i + 1, (size_t)(end - (in.data + i + 1))};
  uint32_t cp = 0;
  if(text_is(entity, "amp")) cp = '&';
  else if(text_is(entity, "quot")) cp = '"';
  else if(text_is(entity, "apos") || text_is(entity, "#39")) cp = '\'';
  else if(text_is(entity, "lt")) cp = '<';
  else if(text_is(entity, "gt")) cp = '>';
  else if(text_is(entity, "nbsp")) cp = 160;
  else if(entity.size && entity.data[0] == '#') {
   size_t k = 1;
   unsigned base = 10;
   if(k < entity.size && (entity.data[k] == 'x' || entity.data[k] == 'X')) {
    base = 16;
    ++k;
   }
   if(k == entity.size) return (strview){};
   for(; k < entity.size; ++k) {
    unsigned char digit = (unsigned char)entity.data[k];
    unsigned v = ascii_digit(digit)               ? (unsigned)(digit - '0')
                 : digit >= 'a' && digit <= 'f'   ? (unsigned)(digit - 'a') + 10U
                   : digit >= 'A' && digit <= 'F' ? (unsigned)(digit - 'A') + 10U
                                                  : 16;
    if(v >= base || cp > (0x10ffffU - v) / base) return (strview){};
    cp = cp * base + v;
   }
  } else return (strview){};
  if(!cp || (cp >= 0xd800 && cp <= 0xdfff)) return (strview){};
  size_t n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
  if(n > capacity - used) return (strview){};
  if(n == 1) buffer[used] = (char)cp;
  else {
   uint32_t bits = cp;
   for(size_t j = n - 1; j > 0; --j) {
    buffer[used + j] = (char)(0x80U | (bits & 0x3fU));
    bits >>= 6;
   }
   buffer[used] = (char)((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | bits);
  }
  used += n;
  i = (size_t)(end - in.data);
 }
 return (strview){buffer, used};
}
