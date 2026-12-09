// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../codec/media-io.h"
#include "cancel.h"
#include "../media.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
typedef struct in_ops {
 io_read read;
 const uint8_t *(*borrow)(void *context, size_t count);
 io_seek seek;
 bool (*can_seek)(const void *context);
 io_tell tell;
 io_size size;
 io_check check;
 iorc (*begin_operation)(void *context, cancel_token *cancel, uint64_t deadline_ns);
 void (*end_operation)(void *context);
 void (*cancel)(void *context);
 void (*destroy)(void *context);
 io_segments segments;
 io_segment segment;
 void (*prefetch_segment)(void *context, size_t segment, bool retain_only);
} in_ops;
struct media_input {
 _Atomic size_t references;
 atomic_uchar phase;
 cancel_sub subscription;
 void *context;
 in_ops ops;
 cancel_token *cancel;
 uint64_t deadline_ns;
};
iorc input_create(void *context, const in_ops *ops, media_input **out);
bool in_is_seekable(const media_input *input);
bool in_is_segmented(const media_input *input);
iorc in_begin_op(media_input *input, cancel_token *cancel, uint64_t deadline_mono_ns);
void in_end_op(media_input *input);
iorc media_input_check(media_input *input);
iorc media_input_read(media_input *input, uint8_t *buffer, size_t capacity, size_t *read);
iorc media_input_size(media_input *input, uint64_t *size, bool *known);
ioref in_borrow_io(media_input *input);
