// SPDX-License-Identifier: Apache-2.0
#include "catalog-http.h"
#include "http-media.h"
#include "../http/outbound-policy.h"
#include "clock.h"
#include "../codec/demux.h"
bool http_scheme(strview identifier) { return text_starts_ci(identifier, "http://") || text_starts_ci(identifier, "https://"); }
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
 media_error_code code;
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
 if(media_status != media_ok) return demux_error(error, media_status, "http media metadata inspection failed", true);
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "media metadata inspection cancelled");
 return result_ok;
}
media_result http_load_track(strview identifier, cancel_token *cancel, trackref *track, media_error_view *error) {
 media_input *input = nullptr;
 int64_t duration_ms = 0;
 if(!http_id_valid(identifier)) return error_set(error, result_bad_arg, bad_media_err, "invalid direct http media identifier");
 iorc open_status = http_source_open(identifier.data, identifier.size, false, 0, false, false, &input);
 if(open_status != io_ok) return http_open_error(error, open_status, "direct http media could not be opened");
 media_result status = inspect_input(input, cancel, 0, &duration_ms, error);
 input_release(input);
 bool live = false;
 if(status == media_unsupported) {
  if(error) { *error = (media_error_view){}; }
  input = nullptr;
  uint64_t now = 0;
  if(!mono_now_ns(&now) || now > UINT64_MAX - UINT64_C(8'000'000'000)) return error_set(error, op_failed, error_internal, "live media clock unavailable");
  const uint64_t deadline = now + UINT64_C(8'000'000'000);
  open_status = hls_src_open(identifier.data, identifier.size, cancel, deadline, &input);
  if(open_status != io_ok) return http_open_error(error, open_status, "live http media could not be opened");
  status = inspect_input(input, cancel, deadline, &duration_ms, error);
  input_release(input);
  live = status == result_ok;
  if(live) duration_ms = 0;
 }
 if(status != result_ok) return status;
 if(cancel_wanted(cancel)) return error_set(error, result_cancelled, error_cancelled, "catalog request cancelled");
 const bool seekable = !live && duration_ms > 0;
 *track = (trackref){.stream = live,
                     .seekable = seekable,
                     .duration_verified = seekable,
                     .identifier = identifier,
                     .source_name = text_from("http"),
                     .title = http_title(identifier),
                     .uri = identifier,
                     .length_ms = duration_ms};
 return result_ok;
}
