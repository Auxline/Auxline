// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../codec/media-io.h"
#include "../media.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
typedef struct in_ops {
 iorc (*read)(void *context, uint8_t *buffer, size_t capacity, size_t *read);
 const uint8_t *(*borrow)(void *context, size_t *available);
 iorc (*seek)(void *context, uint64_t position);
 bool (*can_seek)(const void *context);
 iorc (*size)(void *context, uint64_t *size);
 iorc (*check)(void *context);
 void (*begin_operation)(void *context);
 void (*cancel)(void *context);
 void (*destroy)(void *context);
 iorc (*segments)(void *context, const uint64_t **end_us, size_t *count);
 iorc (*segment)(void *context, size_t segment, const uint8_t **data, size_t *size);
 void (*prefetch_segment)(void *context, size_t segment, bool retain_only);
} in_ops;
struct media_input {
 _Atomic size_t references;
 atomic_uchar phase;
 void *context;
 const in_ops *ops;
 uint64_t position;
 cancel_token *cancel;
 uint64_t deadline_ns;
};
media_input *input_init(media_input *input, void *context, const in_ops *ops);
bool in_is_seekable(const media_input *input);
iorc in_begin_op(media_input *input, cancel_token *cancel, uint64_t deadline_mono_ns);
void in_end_op(media_input *input);
iorc media_input_size(const media_input *input, uint64_t *size);
