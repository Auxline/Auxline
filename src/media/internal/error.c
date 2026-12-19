// SPDX-License-Identifier: Apache-2.0
#include "error.h"
#include <string.h>
media_result error_set(media_error_view *view, media_result status, media_error_code code, const char *detail) {
 if(view) *view = (media_error_view){.code = code, .detail = {detail, !detail ? 0 : strlen(detail)}};
 return status;
}
media_result error_bad_media(media_error_view *view, const char *detail) { return error_set(view, media_rejected, bad_media_err, detail); }
media_result error_access_denied(media_error_view *view, const char *detail) { return error_set(view, media_rejected, access_err, detail); }
media_result error_oom(media_error_view *view) { return error_set(view, result_oom, error_internal, "out of memory"); }
media_result demux_error(media_error_view *error, mediastatus status, const char *detail, bool metadata) {
 switch(status) {
 case invalid_argument: return metadata ? error_set(error, result_bad_arg, bad_media_err, detail) : result_bad_arg;
 case media_oom: return metadata ? error_set(error, result_oom, error_internal, detail) : result_oom;
 case no_source: return error_set(error, metadata ? media_unsupported : op_failed, error_no_source, detail);
 case media_eof:
  if(!metadata) return error_set(error, internal_error, error_internal, detail);
  [[fallthrough]];
 case invalid_media: return error_set(error, op_failed, bad_media_err, detail);
 case decode_failure: return error_set(error, op_failed, error_decode, detail);
 case media_ioerr: return error_set(error, op_failed, error_network, detail);
 case media_timeout: return error_set(error, result_timeout, error_timeout, detail);
 case media_cancelled: return error_set(error, result_cancelled, error_cancelled, detail);
 case media_busy: return error_set(error, metadata ? result_busy : op_failed, error_congested, detail);
 default: return error_set(error, internal_error, error_internal, detail);
 }
}
