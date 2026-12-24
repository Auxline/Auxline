// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdlib.h>
[[nodiscard]] static inline void *growarray(void *data, size_t *cap, size_t needed, size_t first, size_t width) {
 if(!*cap) *cap = first;
 while(*cap < needed) *cap *= 2;
 return realloc(data, *cap * width);
}
