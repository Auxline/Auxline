// SPDX-License-Identifier: Apache-2.0
#include "media-io.h"
iorc view_read_exact(const media_input *view, uint8_t *buffer, size_t count) {
 size_t received = 0;
 while(received < count) {
  size_t amount;
  const iorc status = io_view_read(view, buffer + received, count - received, &amount);
  if(status != io_ok) return status;
  received += amount;
 }
 return io_ok;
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
