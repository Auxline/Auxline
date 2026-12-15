// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include "../media.h"
#include <stddef.h>
static inline bool catalog_isrc_normalize(strview value, char output[13]) {
 if(value.size != 12) return false;
 for(size_t index = 0; index < value.size; ++index) {
  const unsigned char character = (unsigned char)value.data[index];
  const bool letter = ascii_alpha(character);
  const bool digit = ascii_digit(character);
  if((index < 2 && !letter) || (index >= 2 && index < 5 && !letter && !digit) || (index >= 5 && !digit)) return false;
  output[index] = (char)(character >= 'a' && character <= 'z' ? character - 'a' + 'A' : character);
 }
 output[12] = '\0';
 return true;
}
