// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static inline size_t utf8_size(const uint8_t *data, size_t size) {
 if(!size) return 0;
 const uint8_t first = data[0];
 if(first < 0x80) return 1;
 size_t width;
 uint8_t low = 0x80, high = 0xbf;
 if(first >= 0xc2 && first <= 0xdf) {
  width = 2;
 } else if(first >= 0xe0 && first <= 0xef) {
  width = 3;
  if(first == 0xe0) low = 0xa0;
  if(first == 0xed) high = 0x9f;
 } else if(first >= 0xf0 && first <= 0xf4) {
  width = 4;
  if(first == 0xf0) low = 0x90;
  if(first == 0xf4) high = 0x8f;
 } else {
  return 0;
 }
 if(size < width || data[1] < low || data[1] > high) return 0;
 for(size_t i = 2; i < width; ++i)
  if((data[i] & 0xc0U) != 0x80) return 0;
 return width;
}
static inline bool utf8_valid(const void *value, size_t size) {
 const uint8_t *data = value;
 if(!data) return size == 0;
 while(size) {
  const size_t width = utf8_size(data, size);
  if(!width) return false;
  data += width;
  size -= width;
 }
 return true;
}
static inline bool utf8_control(uint32_t cp) {
 return (cp >= 0x80 && cp <= 0x9f) || cp == 0x061c || (cp >= 0x200e && cp <= 0x200f) || (cp >= 0x202a && cp <= 0x202e) || (cp >= 0x2066 && cp <= 0x2069);
}
static inline bool utf8_text(const char *value, size_t size, unsigned int flags) {
 const uint8_t *data = (const uint8_t *)value;
 if(!data) return size == 0;
 while(size) {
  const size_t width = utf8_size(data, size);
  if(!width) return false;
  if(width == 1) {
   const uint8_t c = data[0];
   if(c < 32 || c == 127 || ((flags & 1) && c == ' ')) return false;
  } else if((flags & 2)) {
   uint32_t cp = data[0] & (0x7fU >> width);
   for(size_t i = 1; i < width; ++i) cp = (cp << 6) | (data[i] & 0x3fU);
   if(utf8_control(cp)) return false;
  }
  data += width;
  size -= width;
 }
 return true;
}
