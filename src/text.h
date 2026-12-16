// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct strview {
 const char *data;
 size_t size;
} strview;
static inline uint64_t text_hash(strview text) {
 uint64_t hash = UINT64_C(14'695'981'039'346'656'037);
 for(size_t i = 0; i < text.size; ++i) {
  hash ^= (unsigned char)text.data[i];
  hash *= UINT64_C(1'099'511'628'211);
 }
 return hash;
}
static inline void text_free(strview text) { free((void *)(uintptr_t)text.data); }
static inline strview text_view(const char *data, size_t size) { return (strview){data, size}; }
static inline strview text_copyz(char *buffer, strview value) {
 if(value.size) memcpy(buffer, value.data, value.size);
 buffer[value.size] = 0;
 return text_view(buffer, value.size);
}
static inline strview text_from(const char *text) { return text_view(text, strlen(text)); }
static inline bool text_fits(strview text, size_t max_size) { return text.size <= max_size; }
static inline bool text_equal(strview left, strview right) { return left.size == right.size && memcmp(left.data, right.data, left.size) == 0; }
static inline bool text_equal_ci(strview left, strview right) { return left.size == right.size && ascii_eq(left.data, right.data, left.size); }
static inline bool text_is(strview text, const char *literal) { return text_equal(text, text_from(literal)); }
static inline bool text_is_ci(strview text, const char *literal) { return text_equal_ci(text, text_from(literal)); }
static inline strview text_split(strview *rest, int delimiter) {
 const strview input = *rest;
 const char *at = input.size ? memchr(input.data, delimiter, input.size) : nullptr;
 if(!at) {
  *rest = (strview){};
  return input;
 }
 const size_t size = (size_t)(at - input.data);
 *rest = (strview){at + 1, input.size - size - 1};
 return (strview){input.data, size};
}
static inline bool text_take(strview *text, const char *prefix) {
 const size_t size = strlen(prefix);
 if(text->size < size || memcmp(text->data, prefix, size)) return false;
 text->data += size;
 text->size -= size;
 return true;
}
static inline bool text_take_ci(strview *text, const char *prefix) {
 const size_t size = strlen(prefix);
 if(text->size < size || !ascii_eq(text->data, prefix, size)) return false;
 text->data += size;
 text->size -= size;
 return true;
}
static inline bool text_starts(strview text, const char *prefix) { return text_take(&text, prefix); }
static inline bool text_starts_ci(strview text, const char *prefix) { return text_take_ci(&text, prefix); }
