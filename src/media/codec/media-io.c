// SPDX-License-Identifier: Apache-2.0
#include "media-io.h"
static iorc norm_status(iorc status) { return (unsigned)status <= io_failure ? status : io_failure; }
iorc io_view_check(const ioref *view) { return norm_status(view->check(view->context)); }
static iorc read_chunk(const ioref *view, uint8_t *buffer, size_t capacity, size_t *read) {
 iorc status = norm_status(view->check(view->context));
 if(status != io_ok) return status;
 size_t amount = 0;
 status = norm_status(view->read(view->context, buffer, capacity, &amount));
 if(amount > capacity || (status == io_ok) != (amount != 0)) return io_failure;
 if(status != io_ok) return status;
 status = norm_status(view->check(view->context));
 if(status != io_ok) return status;
 *read = amount;
 return io_ok;
}
iorc io_view_read(const ioref *view, uint8_t *buffer, size_t capacity, size_t *read) {
 *read = 0;
 return capacity == 0 ? io_ok : read_chunk(view, buffer, capacity, read);
}
iorc view_read_exact(const ioref *view, uint8_t *buffer, size_t count) {
 size_t received = 0;
 while(received < count) {
  size_t amount;
  const iorc status = read_chunk(view, buffer + received, count - received, &amount);
  if(status != io_ok) return status;
  received += amount;
 }
 return io_ok;
}
iorc io_view_seek(const ioref *view, uint64_t position) {
 iorc status = io_view_check(view);
 if(status != io_ok) return status;
 status = norm_status(view->seek(view->context, position));
 if(status != io_ok) return status;
 return io_view_check(view);
}
iorc io_view_tell(const ioref *view, uint64_t *position) {
 iorc status = io_view_check(view);
 if(status != io_ok) return status;
 status = norm_status(view->tell(view->context, position));
 if(status == io_ok) status = io_view_check(view);
 if(status != io_ok) *position = 0;
 return status;
}
iorc io_view_size(const ioref *view, uint64_t *size, bool *known) {
 *size = 0;
 *known = false;
 iorc status = io_view_check(view);
 if(status != io_ok) return status;
 status = norm_status(view->size(view->context, size, known));
 if(status == io_ok) status = io_view_check(view);
 if(status != io_ok) *known = false;
 if(!*known) *size = 0;
 return status;
}
mediastatus io_media_status(iorc status) {
 switch(status) {
 case io_ok: return media_ok;
 case io_eof: return media_eof;
 case io_cancelled: return media_cancelled;
 case io_timeout: return media_timeout;
 case io_no_source: return no_source;
 case io_busy: return media_busy;
 case io_invalid_state: return invalid_state;
 case io_bad_arg: return invalid_argument;
 case io_oom: return media_oom;
 case io_failure: return media_ioerr;
 }
 return media_ioerr;
}
