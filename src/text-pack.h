// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
#include <stdckdint.h>
#include <stdlib.h>
static inline bool pack_text(char **out, strview **fields, size_t count, bool nul, bool keep_empty) {
 size_t size = 0;
 for(size_t i = 0; i < count; ++i) {
  const strview field = *fields[i];
  if((field.size || (keep_empty && field.data)) && (ckd_add(&size, size, field.size) || ckd_add(&size, size, (size_t)nul))) return false;
 }
 if(!size) {
  *out = nullptr;
  return true;
 }
 char *buffer = malloc(size);
 if(!buffer) return false;
 char *cursor = buffer;
 for(size_t i = 0; i < count; ++i) {
  strview *field = fields[i];
  if(!field->size && !(keep_empty && field->data)) continue;
  memcpy(cursor, field->data, field->size);
  field->data = cursor;
  cursor += field->size;
  if(nul) *cursor++ = 0;
 }
 *out = buffer;
 return true;
}
