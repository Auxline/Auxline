// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include "text.h"
static inline bool url_byte(strview input, size_t *index, unsigned char *out, bool plus_space) {
 unsigned char c = (unsigned char)input.data[*index];
 if(c == '%') {
  if(input.size - *index < 3) return false;
  const int high = ascii_hex((unsigned char)input.data[*index + 1U]);
  const int low = ascii_hex((unsigned char)input.data[*index + 2U]);
  if(high < 0 || low < 0) return false;
  c = (unsigned char)(high * 16 + low);
  *index += 2;
 } else if(plus_space && c == '+') c = ' ';
 *out = c;
 return true;
}
static inline bool url_decode(strview input, char *output, size_t cap, size_t *size, bool reject_nul, bool plus_space) {
 size_t used = 0;
 for(size_t i = 0; i < input.size; ++i) {
  unsigned char c;
  if(!url_byte(input, &i, &c, plus_space) || (reject_nul && !c) || used == cap) return false;
  output[used++] = (char)c;
 }
 *size = used;
 return true;
}
