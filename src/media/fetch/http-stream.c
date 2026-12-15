// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "http-stream.h"
#include "redirect.h"
#include "http-fetch.h"
#include <stdatomic.h>
#include <stdckdint.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef struct streamctx {
 media_input *input;
 web_transfer *transfer;
 outbound_url url;
 webcurl_bytes pending;
 atomic_bool cancelled;
 bool terminal;
 iorc terminal_status;
 uint64_t position;
 long response_status;
 bool metaint_seen;
 size_t icy_metaint;
 webcurl_bytes location;
 bool hls_mime;
} streamctx;
static bool is_hls_mime(const char *value, size_t length) {
 if(length < 7) return false;
 for(size_t offset = 0; offset <= length - 7U; ++offset) {
  if(ascii_eq(value + offset, "mpegurl", 7)) return true;
 }
 return false;
}
static bool stream_read_head(streamctx *context, const webcurl_http_head *head) {
 if(!head || head->status < 200 || head->status > 599) return false;
 context->response_status = (long)head->status;
 bool encoding = false;
 for(size_t index = 0; index < head->field_count; ++index) {
  const webcurl_field field = head->fields[index];
  if(!http_field_fits(field)) return false;
  const char *value = (const char *)field.value.data;
  const size_t length = field.value.len;
  if(http_field_is(field.name, "icy-metaint")) {
   uint64_t parsed;
   if(context->metaint_seen || !ascii_uint(value, length, 10, 16U * 1024U * 1024U, &parsed)) return false;
   context->icy_metaint = (size_t)parsed;
   context->metaint_seen = true;
  } else if(http_field_is(field.name, "location")) {
   if(context->location.data || !http_header_text(value, length)) return false;
   context->location = field.value;
  } else if(http_field_is(field.name, "content-encoding")) {
   if(encoding || !http_field_is(field.value, "identity")) return false;
   encoding = true;
  } else if(http_field_is(field.name, "content-type")) {
   context->hls_mime |= is_hls_mime(value, length);
  }
 }
 return true;
}
static iorc stream_status_code(long status) {
 if(status >= 200 && status < 300) return io_no_source;
 if(status >= 400 && status < 500 && status != 408 && status != 429) return io_no_source;
 return io_failure;
}
static iorc stream_check_op(streamctx *context) {
 if(atomic_load_explicit(&context->cancelled, memory_order_acquire)) return io_cancelled;
 return media_input_check(context->input);
}
static void stream_reset_reply(streamctx *context) {
 context->response_status = 0;
 context->metaint_seen = false;
 context->icy_metaint = 0;
 context->location = (webcurl_bytes){};
 context->hls_mime = false;
}
static webcurl_result stream_xfer_check(void *opaque) { return http_checked(stream_check_op(opaque)); }
static iorc stream_xfer_status(streamctx *context, webcurl_result result) { return http_xfer_error(stream_check_op(context), result); }
static void http_stream_close(streamctx *context) {
 context->pending = (webcurl_bytes){};
 http_close(&context->transfer);
}
static void stream_cleanup(void *opaque) {
 streamctx *context = opaque;
 http_stream_close(context);
 free(context);
}
static iorc stream_start(streamctx *context) {
 webcurl_url url = {};
 char authority[url_host_max + 8U];
 size_t auth_len;
 const iorc prepared = http_prepare(&context->url, &url, authority, sizeof(authority), &auth_len);
 if(prepared != io_ok) return prepared;
 const webcurl_field fields[] = {
 {http_text("Host"), {(const uint8_t *)authority, auth_len}}, {http_text("User-Agent"), http_text(useragent)}, {http_text("Accept"), http_text("*/*")},
 {http_text("Accept-Encoding"), http_text("identity")},       {http_text("Icy-MetaData"), http_text("1")},     {http_text("Connection"), http_text("close")}};
 const webcurl_request request = {.method = http_text("GET"), .target = http_text(url.target), .fields = fields, .field_count = _Countof(fields)};
 const media_web_check check = {stream_xfer_check, context};
 const int64_t now = webcurl_now_ms();
 int64_t deadline;
 if(now < 0 || ckd_add(&deadline, now, 3000)) return io_failure;
 bool busy;
 const webcurl_result result = web_transfer_open(&url, &request, true, UINT64_MAX, &check, deadline, &busy, &context->transfer);
 return result == wc_ok ? io_ok : busy ? io_busy : stream_xfer_status(context, result);
}
static bool stream_m3u_url(const outbound_url *url) {
 const char *authority = strstr(url->value, "://");
 if(!authority) return true;
 const char *path = strchr(authority + 3, '/');
 if(!path) return false;
 const char *end = memchr(path, '?', url->value_length - (size_t)(path - url->value));
 const size_t n = (size_t)((end ? end : url->value + url->value_length) - path);
 return (n >= 5 && ascii_eq(path + n - 5, ".m3u8", 5)) || (n >= 4 && ascii_eq(path + n - 4, ".m3u", 4));
}
static iorc stream_redirect(streamctx *context, redirects *history) {
 outbound_url next;
 const iorc status = next_url(history, &context->url, (const char *)context->location.data, context->location.len, &next, stream_m3u_url);
 if(status != io_ok) return status;
 http_stream_close(context);
 context->url = next;
 return io_ok;
}
static void stream_set_terminal(streamctx *context, iorc status) {
 http_stream_close(context);
 context->terminal = true;
 context->terminal_status = status;
}
static bool stream_step(streamctx *context, webcurl_result *result, webcurl_bytes *body) {
 const media_web_check check = {stream_xfer_check, context};
 const int64_t now = webcurl_now_ms();
 int64_t deadline;
 if(now < 0 || ckd_add(&deadline, now, 30000)) return false;
 *result = web_transfer_step(context->transfer, &check, deadline, body);
 return true;
}
static iorc stream_wait_head(streamctx *context) {
 webcurl_bytes body;
 webcurl_result result;
 if(!stream_step(context, &result, &body)) return io_failure;
 if(result != wc_headers) return stream_xfer_status(context, result);
 const webcurl_http_head *head = web_transfer_head(context->transfer);
 if(!stream_read_head(context, head)) return io_failure;
 if(head->status == 200 && head->has_length && !head->content_length) return io_failure;
 return io_ok;
}
static iorc http_stream_read(void *opaque, uint8_t *buffer, size_t capacity, size_t *read) {
 streamctx *context = opaque;
 *read = 0;
 if(!capacity) return io_ok;
 iorc status = stream_check_op(context);
 if(status == io_cancelled) {
  stream_set_terminal(context, status);
  return status;
 }
 if(status != io_ok) return status;
 if(context->terminal) return context->terminal_status;
 if(!context->transfer) return io_invalid_state;
 if(!context->pending.len) {
  webcurl_bytes body;
  webcurl_result result;
  if(!stream_step(context, &result, &body)) return io_failure;
  if(result == wc_done) {
   stream_set_terminal(context, io_eof);
   return io_eof;
  }
  if(result != wc_body) {
   status = stream_xfer_status(context, result);
   if(status != io_timeout || stream_check_op(context) != io_timeout) stream_set_terminal(context, status);
   return status;
  }
  context->pending = body;
 }
 const size_t amount = capacity < context->pending.len ? capacity : context->pending.len;
 uint64_t position;
 if(!amount || ckd_add(&position, context->position, amount)) return io_failure;
 memcpy(buffer, context->pending.data, amount);
 context->pending.data += amount;
 context->pending.len -= amount;
 context->position = position;
 *read = amount;
 return io_ok;
}
static iorc http_stream_tell(void *opaque, uint64_t *position) {
 streamctx *context = opaque;
 *position = context->position;
 return io_ok;
}
static iorc http_stream_check(void *opaque) {
 streamctx *context = opaque;
 if(atomic_load_explicit(&context->cancelled, memory_order_acquire)) return io_cancelled;
 if(context->terminal && context->terminal_status != io_eof && !context->pending.len) return context->terminal_status;
 return io_ok;
}
static void http_stream_cancel(void *opaque) {
 streamctx *context = opaque;
 atomic_store_explicit(&context->cancelled, true, memory_order_release);
}
iorc stream_src_open(const char *url, size_t url_length, cancel_token *cancel, uint64_t deadline_mono_ns, size_t *meta_interval, media_input **out) {
 streamctx *context = nullptr;
 media_input *input = nullptr;
 in_ops operations = {};
 redirects history = {};
 iorc status;
 *out = nullptr;
 *meta_interval = 0;
 outbound_url parsed = {};
 if(!out_parse_url(url, url_length, &parsed) || stream_m3u_url(&parsed)) return io_no_source;
 context = calloc(1, sizeof(*context));
 if(!context) return io_oom;
 atomic_init(&context->cancelled, false);
 context->url = parsed;
 if(!save_url(&history, &context->url)) {
  stream_cleanup(context);
  return io_oom;
 }
 operations.read = http_stream_read;
 operations.tell = http_stream_tell;
 operations.check = http_stream_check;
 operations.cancel = http_stream_cancel;
 operations.destroy = stream_cleanup;
 status = input_create(context, &operations, &input);
 if(status != io_ok) {
  stream_cleanup(context);
  free_urls(&history);
  return status;
 }
 context->input = input;
 status = in_begin_op(input, cancel, deadline_mono_ns);
 if(status != io_ok) {
  input_release(input);
  free_urls(&history);
  return status;
 }
 for(;;) {
  stream_reset_reply(context);
  status = stream_start(context);
  if(status != io_ok) break;
  status = stream_wait_head(context);
  if(status != io_ok) break;
  if(http_redirect_status(context->response_status)) {
   status = stream_redirect(context, &history);
   if(status == io_ok) continue;
   break;
  }
  if(context->response_status != 200) {
   status = stream_status_code(context->response_status);
   break;
  }
  if(context->hls_mime) {
   status = io_no_source;
   break;
  }
  *meta_interval = context->metaint_seen ? context->icy_metaint : 0;
  status = io_ok;
  break;
 }
 in_end_op(input);
 free_urls(&history);
 if(status != io_ok) {
  input_release(input);
  return status;
 }
 *out = input;
 return io_ok;
}
