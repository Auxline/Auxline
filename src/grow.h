// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdckdint.h>
#include <stdlib.h>
static inline size_t grow_count(size_t capacity, size_t needed, size_t initial, size_t limit) {
 size_t count = capacity ? capacity : initial < limit ? initial : limit;
 while(count < needed) {
  if(count > limit / 2U) return limit;
  count *= 2;
 }
 return count;
}
[[nodiscard]] static inline void *grow_array(void *data, size_t *capacity, size_t needed, size_t initial, size_t limit, size_t width) {
 const size_t count = grow_count(*capacity, needed, initial, limit);
 size_t size;
 if(count < needed || ckd_mul(&size, count, width)) return nullptr;
 void *next = realloc(data, size);
 if(next) *capacity = count;
 return next;
}
