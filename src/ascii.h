// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdckdint.h>
static inline unsigned char ascii_lower(unsigned char c) { return c >= 'A' && c <= 'Z' ? (unsigned char)(c + ('a' - 'A')) : c; }
static inline bool ascii_digit(unsigned char c) { return c >= '0' && c <= '9'; }
static inline bool ascii_alpha(unsigned char c) { return (unsigned char)(ascii_lower(c) - 'a') < 26; }
static inline bool ascii_alnum(unsigned char c) { return ascii_digit(c) || ascii_alpha(c); }
static inline bool ascii_hostname(const void *text, size_t size) {
 const unsigned char *name = text;
 size_t label = 0;
 for(size_t i = 0; i < size; ++i) {
  const unsigned char c = name[i];
  if(c == '.') {
   if(!label || name[i - 1] == '-') return false;
   label = 0;
  } else if((!ascii_alnum(c) && c != '-') || (!label && c == '-') || ++label > 63) {
   return false;
  }
 }
 return label != 0 && name[size - 1] != '-';
}
static inline bool ascii_visible(const char *text, size_t size) {
 for(size_t i = 0; i < size; ++i) {
  const unsigned char c = (unsigned char)text[i];
  if(c < 0x21 || c > 0x7e) return false;
 }
 return true;
}
static inline bool ascii_eq(const void *left, const void *right, size_t length) {
 const unsigned char *a = left, *b = right;
 for(size_t i = 0; i < length; ++i)
  if(ascii_lower(a[i]) != ascii_lower(b[i])) return false;
 return true;
}
static inline int ascii_hex(unsigned char c) {
 if(c >= '0' && c <= '9') return c - '0';
 c = ascii_lower(c);
 return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
static inline bool ascii_uint(const void *text, size_t length, unsigned base, uint64_t max, uint64_t *out) {
 if(!length) return false;
 const unsigned char *bytes = text;
 uint64_t result = 0;
 for(size_t i = 0; i < length; ++i) {
  const unsigned digit = (unsigned)ascii_hex(bytes[i]);
  if(digit >= base || ckd_mul(&result, result, base) || ckd_add(&result, result, digit) || result > max) return false;
 }
 *out = result;
 return true;
}
