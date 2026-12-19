// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
#include <stdlib.h>
static inline void *pack_text(size_t header, strview **fields, size_t count, bool nul) {
 size_t size = header;
 for(size_t i = 0; i < count; ++i) {
  const size_t length = fields[i]->size;
  if(length) size += length + nul;
 }
 char *buffer = malloc(size);
 if(!buffer) return nullptr;
 char *cursor = buffer + header;
 for(size_t i = 0; i < count; ++i) {
  strview *field = fields[i];
  if(!field->size) {
   *field = (strview){};
   continue;
  }
  memcpy(cursor, field->data, field->size);
  field->data = cursor;
  cursor += field->size;
  if(nul) *cursor++ = 0;
 }
 return buffer;
}
