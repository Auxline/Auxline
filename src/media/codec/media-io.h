// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef enum iorc { io_ok = 0, io_eof, io_cancelled, io_timeout, io_no_source, io_busy, io_invalid_state, io_bad_arg, io_oom, io_failure } iorc;
typedef iorc (*io_read)(void *context, uint8_t *buffer, size_t capacity, size_t *read);
typedef iorc (*io_seek)(void *context, uint64_t position);
typedef iorc (*io_tell)(void *context, uint64_t *position);
typedef iorc (*io_size)(void *context, uint64_t *size, bool *known);
typedef iorc (*io_check)(void *context);
typedef iorc (*io_segments)(void *context, const uint64_t **end_us, size_t *count);
typedef iorc (*io_segment)(void *context, size_t segment, const uint8_t **data, size_t *size);
typedef struct ioref {
 void *context;
 io_read read;
 io_seek seek;
 io_tell tell;
 io_size size;
 io_check check;
 iorc (*borrow)(void *context, size_t count, const uint8_t **data);
 io_segments segments;
 io_segment segment;
 void (*prefetch_segment)(void *context, size_t segment, bool retain_only);
} ioref;
iorc io_view_check(const ioref *view);
iorc io_view_read(const ioref *view, uint8_t *buffer, size_t capacity, size_t *read);
iorc view_read_exact(const ioref *view, uint8_t *buffer, size_t count);
iorc io_view_seek(const ioref *view, uint64_t position);
iorc io_view_tell(const ioref *view, uint64_t *position);
iorc io_view_size(const ioref *view, uint64_t *size, bool *known);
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
static inline mediastatus io_known_span(const ioref *io, uint64_t *pos, uint64_t *size, bool packet) {
 bool known;
 iorc status = io_view_tell(io, pos);
 if(status == io_ok) status = io_view_size(io, size, &known);
 if(status != io_ok) return packet ? packet_status(status) : io_media_status(status);
 if(!known) return no_source;
 return *pos <= *size ? media_ok : invalid_media;
}
