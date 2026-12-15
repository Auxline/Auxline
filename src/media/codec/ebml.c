// SPDX-License-Identifier: Apache-2.0
#include "ebml.h"
bool ebml_vint_decode(const uint8_t *bytes, size_t available, int id, ebml_vint *result, size_t *consumed) {
 *result = (ebml_vint){};
 *consumed = 0;
 if(!available) return false;
 const unsigned width = ebml_vint_width(bytes[0], id);
 if(!width || available < width) return false;
 const uint8_t marker = (uint8_t)(UINT8_C(0x80) >> (width - 1));
 uint64_t value = id ? bytes[0] : (uint64_t)(bytes[0] & (uint8_t)(marker - 1));
 for(unsigned i = 1; i < width; ++i) value = (value << 8) | bytes[i];
 const uint64_t marker_value = UINT64_C(1) << (width * 7);
 if(id) {
  const uint64_t minimum = width == 1 ? marker_value : marker_value + (marker_value >> 7) - 1;
  if(value < minimum || value == marker_value * 2 - 1) return false;
 }
 result->value = value;
 result->width = width;
 result->unknown = !id && value == marker_value - 1;
 *consumed = width;
 return true;
}
bool ebml_element_decode(const uint8_t *bytes, size_t available, uint64_t absolute, uint64_t limit, ebml_element *result) {
 *result = (ebml_element){};
 if(absolute > limit || available > limit - absolute) return false;
 ebml_vint id = {};
 ebml_vint size = {};
 size_t id_size = 0;
 size_t size_size = 0;
 if(!ebml_vint_decode(bytes, available, 1, &id, &id_size) || !ebml_vint_decode(bytes + id_size, available - id_size, 0, &size, &size_size)) return false;
 const size_t header_size = id_size + size_size;
 const uint64_t data = absolute + header_size;
 if(!size.unknown && size.value > limit - data) return false;
 result->id = (uint32_t)id.value;
 result->header = absolute;
 result->data = data;
 result->end = size.unknown ? limit : data + size.value;
 result->unknown = size.unknown;
 return true;
}
