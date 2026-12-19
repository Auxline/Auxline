// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "byte-order.h"
typedef struct {
 uint64_t value;
 unsigned width;
} ebml_vint;
typedef struct {
 uint32_t id;
 uint64_t header;
 uint64_t data;
 uint64_t end;
 bool unknown;
} ebml_element;
static inline unsigned ebml_vint_width(uint8_t first) { return first ? (unsigned)(__builtin_clz((unsigned)first) - __builtin_clz(0x80U) + 1) : 0; }
static inline uint64_t ebml_vint_value(const uint8_t *bytes, unsigned width) { return read_be(bytes, width) - (UINT64_C(1) << (width * 7)); }
static inline bool ebml_vint_decode(const uint8_t *bytes, size_t available, ebml_vint *result) {
 if(!available) return false;
 const unsigned width = ebml_vint_width(bytes[0]);
 if(!width || width > available) return false;
 *result = (ebml_vint){.value = ebml_vint_value(bytes, width), .width = width};
 return true;
}
