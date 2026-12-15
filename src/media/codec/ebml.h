// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static inline unsigned ebml_vint_width(uint8_t first, int id) {
 if(id && id != 1) return 0;
 unsigned width = 1;
 uint8_t marker = 0x80;
 while(width <= 8 && !(first & marker)) {
  marker >>= 1;
  ++width;
 }
 return width <= (id ? 4 : 8) ? width : 0;
}
typedef struct {
 uint64_t value;
 unsigned width;
 bool unknown;
} ebml_vint;
typedef struct {
 uint32_t id;
 uint64_t header;
 uint64_t data;
 uint64_t end;
 bool unknown;
} ebml_element;
bool ebml_vint_decode(const uint8_t *bytes, size_t available, int id, ebml_vint *result, size_t *consumed);
bool ebml_element_decode(const uint8_t *bytes, size_t available, uint64_t absolute, uint64_t limit, ebml_element *result);
