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
static inline void textfree(strview text) { free((void *)(uintptr_t)text.data); }
static inline strview textcopyz(char *buffer, strview value) {
 memcpy(buffer, value.data, value.size);
 buffer[value.size] = 0;
 return (strview){buffer, value.size};
}
static inline strview textfrom(const char *text) { return (strview){text, strlen(text)}; }
static inline bool textequal(strview left, strview right) { return left.size == right.size && memcmp(left.data, right.data, left.size) == 0; }
static inline bool textis(strview text, const char *literal) { return textequal(text, textfrom(literal)); }
static inline bool sameci(strview text, const char *literal) { return text.size == strlen(literal) && asciieq(text.data, literal, text.size); }
static inline strview textsplit(strview *rest, int sep) {
 const strview all = *rest;
 const char *at = memchr(all.data, sep, all.size);
 if(!at) {
  *rest = (strview){};
  return all;
 }
 const size_t size = (size_t)(at - all.data);
 *rest = (strview){at + 1, all.size - size - 1};
 return (strview){all.data, size};
}
static inline bool texttake(strview *text, const char *prefix) {
 const size_t size = strlen(prefix);
 if(text->size < size || memcmp(text->data, prefix, size)) return false;
 text->data += size;
 text->size -= size;
 return true;
}
static inline bool takeci(strview *text, const char *prefix) {
 const size_t size = strlen(prefix);
 if(text->size < size || !asciieq(text->data, prefix, size)) return false;
 text->data += size;
 text->size -= size;
 return true;
}
static inline bool textstarts(strview text, const char *prefix) { return texttake(&text, prefix); }
static inline bool startsci(strview text, const char *prefix) { return takeci(&text, prefix); }
static inline strview texttrim(strview text) {
 while(text.size && strchr(" \t\r\n", *text.data)) {
  ++text.data;
  --text.size;
 }
 while(text.size && strchr(" \t\r\n", text.data[text.size - 1])) --text.size;
 return text;
}
