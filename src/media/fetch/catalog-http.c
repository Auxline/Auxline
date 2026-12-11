// SPDX-License-Identifier: Apache-2.0
#include "catalog-http.h"
#include "ascii.h"
#include "http-media.h"
#include "../http/outbound-policy.h"
#include "../internal/cancel.h"
#include "clock.h"
#include "../codec/demux.h"
bool http_scheme(strview identifier) {
 if(identifier.size < 7 || !ascii_eq(identifier.data, "http", 4)) return false;
 const size_t separator = ascii_lower((unsigned char)identifier.data[4]) == 's' ? 5 : 4;
 return identifier.size >= separator + 3 && !memcmp(identifier.data + separator, "://", 3);
}
bool http_id_valid(strview identifier) {
 outbound_url parsed = {};
 return http_scheme(identifier) && out_parse_url(identifier.data, identifier.size, &parsed);
}
static strview http_title(strview identifier) {
 static const char fallback[] = "untitled stream";
 size_t end = identifier.size;
 size_t last_slash = SIZE_MAX;
 for(size_t i = 0; i < end; ++i) {
  const char c = identifier.data[i];
  if(c == '?' || c == '#') {
   end = i;
   break;
  }
  if(c == '/') last_slash = i;
 }
 if(last_slash == SIZE_MAX || last_slash + 1u >= end) return (strview){fallback, sizeof(fallback) - 1u};
 return (strview){identifier.data + last_slash + 1u, end - last_slash - 1u};
}
typedef struct http_error {
 media_result status;
 uint32_t code;
} http_error;
media_result http_open_error(media_error_view *error, iorc status, const char *detail) {
 const http_error mapped = (const http_error[]){
 [io_ok] = {result_ok, error_internal},
 [io_eof] = {op_failed, error_network},
 [io_cancelled] = {result_cancelled, error_cancelled},
 [io_timeout] = {result_timeout, error_timeout},
 [io_no_source] = {media_unsupported, access_err},
 [io_busy] = {result_busy, error_congested},
 [io_invalid_state] = {op_failed, error_internal},
 [io_bad_arg] = {result_bad_arg, bad_media_err},
 [io_oom] = {result_oom, error_internal},
 [io_failure] = {op_failed, error_network},
 }[status];
 return error_set(error, status == io_ok ? internal_error : mapped.status, mapped.code, detail);
}
static media_result inspect_input(media_input *input, cancel_token *cancel, uint64_t deadline_ns, int64_t *duration_ms, media_error_view *error) {
 iorc io_status;
 *duration_ms = 0;
 io_status = in_begin_op(input, cancel, deadline_ns);
 if(io_status != io_ok) return http_open_error(error, io_status, "media metadata inspection could not start");
 ioref io = in_borrow_io(input);
 MediaDemuxer *demuxer = nullptr;
 mediastatus media_status = demux_open(&io, 0, &demuxer);
 if(media_status == media_ok) {
  const int64_t duration = demuxer_get_info(demuxer)->duration_ms;
  if(duration < 0 || duration > INT64_C(8'640'000'000)) media_status = invalid_media;
  else *duration_ms = duration;
 }
 media_demuxer_close(demuxer);
 in_end_op(input);
 if(media_status != media_ok) {
  const http_error mapped = (const http_error[]){
  [invalid_argument] = {result_bad_arg, bad_media_err},
  [invalid_media] = {op_failed, bad_media_err},
  [no_source] = {media_unsupported, error_no_source},
  [decode_failure] = {op_failed, error_decode},
  [media_oom] = {result_oom, error_internal},
  [media_ioerr] = {op_failed, error_network},
  [media_eof] = {op_failed, bad_media_err},
  [media_cancelled] = {result_cancelled, error_cancelled},
  [media_timeout] = {result_timeout, error_timeout},
  [media_busy] = {result_busy, error_congested},
  [invalid_state] = {internal_error, error_internal},
  }[media_status];
  return error_set(error, mapped.status, mapped.code, "http media metadata inspection failed");
 }
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "media metadata inspection cancelled");
 return result_ok;
}
media_result http_load_track(strview identifier, cancel_token *cancel, trackref *track, media_error_view *error) {
 media_input *input = nullptr;
 iorc open_status;
 media_result status;
 int64_t duration_ms = 0;
 if(!http_id_valid(identifier)) return error_set(error, result_bad_arg, bad_media_err, "invalid direct http media identifier");
 open_status = http_source_open(identifier.data, identifier.size, false, 0, false, false, &input);
 if(open_status != io_ok) return http_open_error(error, open_status, "direct http media could not be opened");
 status = inspect_input(input, cancel, 0, &duration_ms, error);
 input_release(input);
 bool live = false;
 if(status == media_unsupported) {
  if(error) { *error = (media_error_view){}; }
  input = nullptr;
  uint64_t now = 0;
  if(!mono_now_ns(&now) || now > UINT64_MAX - UINT64_C(8'000'000'000)) return error_set(error, op_failed, error_internal, "live media clock unavailable");
  open_status = hls_src_open(identifier.data, identifier.size, cancel, now + UINT64_C(8'000'000'000), &input);
  if(open_status != io_ok) return http_open_error(error, open_status, "live http media could not be opened");
  status = inspect_input(input, cancel, now + UINT64_C(8'000'000'000), &duration_ms, error);
  input_release(input);
  live = status == result_ok;
  if(live) duration_ms = 0;
 }
 if(status != result_ok) return status;
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "catalog request cancelled");
 *track = (trackref){};
 track->stream = live;
 track->seekable = !live && duration_ms > 0;
 track->duration_verified = track->seekable;
 track->identifier = identifier;
 track->source_name = (strview){"http", sizeof("http") - 1u};
 track->title = http_title(identifier);
 track->uri = identifier;
 track->length_ms = duration_ms;
 return result_ok;
}
