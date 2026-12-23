// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdckdint.h>
#include <stdlib.h>
[[nodiscard]] static inline void *growarray(void *data, size_t *cap, size_t needed, size_t first, size_t width) {
 size_t count = *cap ? *cap : first, size;
 while(count < needed)
  if(ckd_mul(&count, count, 2)) return nullptr;
 if(ckd_mul(&size, count, width)) return nullptr;
 void *next = realloc(data, size);
 if(next) *cap = count;
 return next;
}
