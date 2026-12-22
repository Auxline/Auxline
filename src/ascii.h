// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdckdint.h>
static inline unsigned char asciilower(unsigned char c) { return c >= 'A' && c <= 'Z' ? (unsigned char)(c + ('a' - 'A')) : c; }
static inline bool asciidigit(unsigned char c) { return c >= '0' && c <= '9'; }
static inline bool asciialnum(unsigned char c) { return asciidigit(c) || (unsigned char)(asciilower(c) - 'a') < 26; }
static inline bool asciieq(const void *left, const void *right, size_t length) {
 const unsigned char *a = left, *b = right;
 for(size_t i = 0; i < length; ++i)
  if(asciilower(a[i]) != asciilower(b[i])) return false;
 return true;
}
static inline int asciihex(unsigned char c) {
 if(c >= '0' && c <= '9') return c - '0';
 c = asciilower(c);
 return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
static inline bool asciiuint(const void *text, size_t length, unsigned base, uint64_t max, uint64_t *out) {
 if(!length) return false;
 const unsigned char *bytes = text;
 uint64_t result = 0;
 for(size_t i = 0; i < length; ++i) {
  const unsigned digit = (unsigned)asciihex(bytes[i]);
  if(digit >= base || ckd_mul(&result, result, base) || ckd_add(&result, result, digit) || result > max) return false;
 }
 *out = result;
 return true;
}
