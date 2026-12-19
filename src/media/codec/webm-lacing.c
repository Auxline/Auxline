// SPDX-License-Identifier: Apache-2.0
#include "webm-lacing.h"
#include "ebml.h"
bool webm_lacing_decode(const uint8_t *payload, size_t payload_size, unsigned mode, size_t max_block, webm_lacing *result) {
 const size_t count = (size_t)payload[0] + 1;
 if(count < 2) return false;
 size_t position = 1;
 if(mode == 2) {
  const size_t remaining = payload_size - position;
  if(remaining % count != 0) return false;
  const size_t frame_size = remaining / count;
  for(size_t i = 0; i < count; ++i) result->frame_sizes[i] = frame_size;
 } else if(mode == 1) {
  for(size_t i = 0; i + 1 < count; ++i) {
   size_t frame_size = 0;
   for(;;) {
    if(position >= payload_size) return false;
    const uint8_t value = payload[position++];
    frame_size += value;
    if(frame_size > max_block) return false;
    if(value != UINT8_MAX) break;
   }
   result->frame_sizes[i] = frame_size;
  }
 } else {
  ebml_vint first = {};
  if(!ebml_vint_decode(payload + position, payload_size - position, &first) || first.value > max_block) return false;
  result->frame_sizes[0] = (size_t)first.value;
  position += first.width;
  for(size_t i = 1; i + 1 < count; ++i) {
   ebml_vint delta = {};
   if(!ebml_vint_decode(payload + position, payload_size - position, &delta)) return false;
   position += delta.width;
   const uint64_t bias = (UINT64_C(1) << (delta.width * 7 - 1)) - 1;
   const int64_t adjustment = (int64_t)delta.value - (int64_t)bias;
   const int64_t previous = (int64_t)result->frame_sizes[i - 1];
   const int64_t next = previous + adjustment;
   if(next <= 0 || (uint64_t)next > max_block) return false;
   result->frame_sizes[i] = (size_t)next;
  }
 }
 size_t remaining = payload_size - position;
 for(size_t i = 0; i + 1 < count; ++i) {
  if(!result->frame_sizes[i] || result->frame_sizes[i] > max_block || result->frame_sizes[i] > remaining) return false;
  remaining -= result->frame_sizes[i];
 }
 if(!remaining || remaining > max_block) return false;
 result->frame_sizes[count - 1] = remaining;
 result->frame_count = count;
 result->header_size = position;
 return true;
}
