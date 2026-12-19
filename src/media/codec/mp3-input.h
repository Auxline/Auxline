// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "demux.h"
#include <string.h>
typedef struct mp3_input {
 uint8_t bytes[16384];
 uint64_t offset;
 size_t start;
 size_t size;
 bool eof;
} mp3_input;
mediastatus mp3_probe(const demux_source *source, bool *matches);
static inline void mp3_consume(mp3_input *input, size_t size) {
 input->start += size;
 input->size -= size;
}
static inline iorc mp3_fill(mp3_input *input, const media_input *io, const uint64_t *end, size_t wanted) {
 if(input->eof) return io_ok;
 const size_t limit = sizeof(input->bytes);
 if(wanted > limit) wanted = limit;
 if(input->start > limit || input->size > limit - input->start) return end ? io_invalid_state : io_failure;
 const size_t need = wanted > input->size ? wanted - input->size : 0;
 if(input->start && need > limit - input->start - input->size) {
  if(input->size) memmove(input->bytes, input->bytes + input->start, input->size);
  input->start = 0;
 }
 while(input->size < (end ? limit - input->start : wanted)) {
  size_t room = limit - input->start - input->size;
  if(end) {
   if(input->offset >= *end) room = 0;
   else if(room > *end - input->offset) room = (size_t)(*end - input->offset);
  }
  size_t amount = 0;
  const iorc status = room ? io_view_read(io, input->bytes + input->start + input->size, room, &amount) : io_eof;
  if(status == io_eof) {
   input->eof = true;
   break;
  }
  if(status != io_ok) return status;
  input->size += amount;
  input->offset += amount;
 }
 return io_ok;
}
