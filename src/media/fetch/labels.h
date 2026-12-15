// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media.h"
#include <stddef.h>
static inline bool label_valid(strview value, size_t limit) {
 if(!value.size || value.size > limit) return false;
 bool nonblank = false;
 for(size_t index = 0; index < value.size; ++index) {
  const unsigned char character = (unsigned char)value.data[index];
  if(character < 32 || character == 127) return false;
  nonblank = nonblank || character != ' ';
 }
 return nonblank;
}
