// SPDX-License-Identifier: Apache-2.0
#include "icy-stream.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
static constexpr size_t icy_replay_cap = 16U * 1024U;
typedef enum icy_state { icy_audio, icy_length, icy_metadata } icy_state;
typedef struct icy_meta {
 size_t interval;
 size_t remaining;
 icy_state state;
 uint8_t raw_buffer[16384];
 size_t raw_offset;
 size_t raw_size;
} icy_meta;
typedef struct icy_in_context {
 media_input *source;
 bool source_op_active;
 uint8_t replay_buffer[icy_replay_cap];
 size_t replay_size;
 size_t replay_offset;
 uint64_t logical_pos;
 bool replay_active;
 bool eof;
 bool failed;
 bool has_metadata;
 icy_meta metadata[];
} icy_in_context;
static iorc icy_input_check(void *opaque) {
 icy_in_context *context = opaque;
 if(!context->source_op_active) return io_invalid_state;
 if(context->failed) return io_failure;
 return media_input_check(context->source);
}
static iorc read_metadata(icy_in_context *context, uint8_t *buffer, size_t capacity, size_t *read) {
 icy_meta *stream = &context->metadata[0];
 *read = 0;
 while(!*read && capacity) {
  if(stream->raw_offset == stream->raw_size) {
   size_t raw_size = 0;
   const iorc status = media_input_read(context->source, stream->raw_buffer, sizeof(stream->raw_buffer), &raw_size);
   if(status == io_eof) return raw_size == 0 && stream->state == icy_audio ? io_eof : io_failure;
   if(status != io_ok) return raw_size == 0 ? status : io_failure;
   if(!raw_size || raw_size > sizeof(stream->raw_buffer)) return io_failure;
   stream->raw_offset = 0;
   stream->raw_size = raw_size;
  }
  const size_t available = stream->raw_size - stream->raw_offset;
  if(stream->state == icy_length) {
   stream->remaining = (size_t)stream->raw_buffer[stream->raw_offset++] * 16u;
   stream->state = stream->remaining != 0 ? icy_metadata : icy_audio;
   if(stream->state == icy_audio) stream->remaining = stream->interval;
   continue;
  }
  size_t count = stream->remaining < available ? stream->remaining : available;
  if(stream->state == icy_audio) {
   if(count > capacity) count = capacity;
   memcpy(buffer, stream->raw_buffer + stream->raw_offset, count);
   *read = count;
  }
  stream->raw_offset += count;
  stream->remaining -= count;
  if(!stream->remaining) {
   stream->state = stream->state == icy_audio ? icy_length : icy_audio;
   if(stream->state == icy_audio) stream->remaining = stream->interval;
  }
 }
 return io_ok;
}
static iorc icy_input_begin(void *opaque, cancel_token *cancel, uint64_t deadline_mono_ns) {
 icy_in_context *context = opaque;
 if(context->failed) return io_failure;
 const iorc status = in_begin_op(context->source, cancel, deadline_mono_ns);
 context->source_op_active = status == io_ok;
 return status;
}
static void icy_input_end(void *opaque) {
 icy_in_context *context = opaque;
 if(context->source_op_active) {
  context->source_op_active = false;
  in_end_op(context->source);
 }
}
static iorc icy_input_read(void *opaque, uint8_t *buffer, size_t capacity, size_t *read) {
 icy_in_context *context = opaque;
 iorc status;
 size_t produced = 0;
 size_t stream_capacity = capacity;
 *read = 0;
 status = icy_input_check(context);
 if(status != io_ok || !capacity) return status;
 if(context->replay_active) {
  if(context->replay_offset < context->replay_size) {
   const size_t remaining = context->replay_size - context->replay_offset;
   produced = capacity < remaining ? capacity : remaining;
   if(context->logical_pos > UINT64_MAX - produced) {
    context->failed = true;
    return io_failure;
   }
   memcpy(buffer, context->replay_buffer + context->replay_offset, produced);
   context->replay_offset += produced;
   context->logical_pos += produced;
   if(context->replay_offset == context->replay_size) {
    context->replay_active = false;
    context->replay_offset = 0;
   }
   *read = produced;
   return io_ok;
  }
  context->replay_active = false;
  context->replay_offset = 0;
 }
 if(context->eof) return io_eof;
 if(context->replay_size < icy_replay_cap) {
  if(context->logical_pos != context->replay_size) {
   context->failed = true;
   return io_failure;
  }
  const size_t replay_left = icy_replay_cap - context->replay_size;
  if(stream_capacity > replay_left) stream_capacity = replay_left;
 }
 status = context->has_metadata ? read_metadata(context, buffer, stream_capacity, &produced) : media_input_read(context->source, buffer, stream_capacity, &produced);
 if(status == io_ok) {
  if(!produced || produced > stream_capacity || context->logical_pos > UINT64_MAX - produced) {
   context->failed = true;
   return io_failure;
  }
  if(context->replay_size < icy_replay_cap) {
   if(context->logical_pos != context->replay_size || produced > icy_replay_cap - context->replay_size) {
    context->failed = true;
    return io_failure;
   }
   memcpy(context->replay_buffer + context->replay_size, buffer, produced);
   context->replay_size += produced;
  }
  context->logical_pos += produced;
  *read = produced;
  return io_ok;
 }
 if(produced) {
  context->failed = true;
  return io_failure;
 }
 if(status == io_eof) context->eof = true;
 else if(status == io_failure) context->failed = true;
 return status;
}
static bool icy_incan_seek(const void *) { return false; }
static iorc icy_input_seek(void *opaque, uint64_t position) {
 icy_in_context *context = opaque;
 iorc status = icy_input_check(context);
 if(status != io_ok) return status;
 if(position || context->logical_pos > context->replay_size) return io_no_source;
 context->logical_pos = 0;
 context->replay_offset = 0;
 context->replay_active = context->replay_size != 0;
 return io_ok;
}
static iorc icy_input_tell(void *opaque, uint64_t *position) {
 icy_in_context *context = opaque;
 *position = context->logical_pos;
 return io_ok;
}
static void icy_input_free(void *opaque) {
 icy_in_context *context = opaque;
 icy_input_end(context);
 input_release(context->source);
 free(context);
}
iorc icy_input_open(media_input *source, size_t meta_interval, media_input **out) {
 *out = nullptr;
 const bool has_metadata = meta_interval != 0;
 icy_in_context *context = calloc(1, sizeof(*context) + (has_metadata ? sizeof(icy_meta) : 0));
 if(!context) return io_oom;
 context->source = source;
 input_retain(source);
 context->has_metadata = has_metadata;
 if(has_metadata) {
  context->metadata[0].interval = meta_interval;
  context->metadata[0].remaining = meta_interval;
 }
 const in_ops ops = {.read = icy_input_read,
                     .can_seek = icy_incan_seek,
                     .seek = icy_input_seek,
                     .tell = icy_input_tell,
                     .check = icy_input_check,
                     .begin_operation = icy_input_begin,
                     .end_operation = icy_input_end,
                     .destroy = icy_input_free};
 const iorc status = input_create(context, &ops, out);
 if(status != io_ok) icy_input_free(context);
 return status;
}
