// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef enum iorc { io_ok = 0, io_eof, io_cancelled, io_timeout, io_no_source, io_busy, io_invalid_state, io_bad_arg, io_oom, io_failure } iorc;
typedef struct media_input media_input;
bool in_is_segmented(const media_input *input);
iorc media_input_check(const media_input *input);
iorc io_view_read(const media_input *input, uint8_t *buffer, size_t capacity, size_t *read);
iorc view_read_exact(const media_input *input, uint8_t *buffer, size_t count);
iorc io_view_seek(const media_input *input, uint64_t position);
iorc io_view_tell(const media_input *input, uint64_t *position);
iorc io_view_size(const media_input *input, uint64_t *size);
iorc io_view_borrow(const media_input *input, const uint8_t **data, size_t *available);
iorc io_view_segments(const media_input *input, const uint64_t **end_us, size_t *count);
iorc io_view_segment(const media_input *input, size_t segment, const uint8_t **data, size_t *size);
void io_view_prefetch(const media_input *input, size_t segment, bool retain_only);
typedef enum mediastatus {
 media_ok = 0,
 invalid_argument,
 invalid_media,
 no_source,
 decode_failure,
 media_oom,
 media_ioerr,
 media_eof,
 media_cancelled,
 media_timeout,
 media_busy,
 invalid_state
} mediastatus;
mediastatus io_media_status(iorc status);
static inline mediastatus packet_status(iorc status) { return status == io_eof ? invalid_media : io_media_status(status); }
