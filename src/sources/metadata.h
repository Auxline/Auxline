// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../text.h"
static inline bool artist_append(char *names, size_t capacity, size_t *used, strview name) {
 const strview sep = *used ? text_from(", ") : (strview){};
 if(sep.size > capacity - *used || name.size > capacity - *used - sep.size) return false;
 if(sep.size) memcpy(names + *used, sep.data, sep.size);
 memcpy(names + *used + sep.size, name.data, name.size);
 *used += sep.size + name.size;
 return true;
}
