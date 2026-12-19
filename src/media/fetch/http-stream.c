// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include <stddefer.h>
#include "http-media.h"
#include "redirect.h"
#include "http-fetch.h"
#include <stdckdint.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
static constexpr size_t icy_replay_cap = 16U * 1024U;
typedef struct streamctx {
 media_input input;
 web_transfer *transfer;
 webcurl_bytes pending;
 iorc terminal;
 size_t interval, audio_left, meta_left;
 size_t replay_size;
 uint8_t replay[icy_replay_cap];
} streamctx;
typedef struct stream_head {
 size_t interval;
 webcurl_bytes location;
 bool hls_mime;
} stream_head;
static bool is_hls_mime(const char *value, size_t length) {
 if(length < 7) return false;
 for(size_t offset = 0; offset <= length - 7U; ++offset) {
  if(ascii_eq(value + offset, "mpegurl", 7)) return true;
 }
 return false;
}
static bool stream_read_head(stream_head *info, const webcurl_http_head *head) {
 for(size_t index = 0; index < head->field_count; ++index) {
  const webcurl_field field = head->fields[index];
  const char *value = (const char *)field.value.data;
  const size_t length = field.value.len;
  if(http_field_is(field.name, "icy-metaint")) {
   uint64_t parsed;
   if(!ascii_uint(value, length, 10, SIZE_MAX, &parsed)) return false;
   info->interval = (size_t)parsed;
  } else if(http_field_is(field.name, "location")) {
   info->location = field.value;
  } else if(http_field_is(field.name, "content-encoding")) {
   if(!http_field_is(field.value, "identity")) return false;
  } else if(http_field_is(field.name, "content-type")) {
   info->hls_mime |= is_hls_mime(value, length);
  }
 }
 return true;
}
static iorc stream_status_code(long status) {
 if(status >= 200 && status < 300) return io_no_source;
 if(status >= 400 && status < 500 && status != 408 && status != 429) return io_no_source;
 return io_failure;
}
static iorc stream_check_op(const streamctx *context) { return media_input_check(&context->input); }
static webcurl_result stream_xfer_check(const void *opaque) { return http_checked(stream_check_op(opaque)); }
static iorc stream_xfer_status(streamctx *context, webcurl_result result) { return http_xfer_error(stream_check_op(context), result); }
static void stream_cleanup(void *opaque) {
 streamctx *context = opaque;
 web_transfer_free(context->transfer);
 free(context);
}
static iorc stream_start(streamctx *context, const outbound_url *target) {
 webcurl_url url = {};
 char authority[url_host_max + 8U];
 size_t auth_len;
 const iorc prepared = http_prepare(target, &url, authority, sizeof(authority), &auth_len);
 if(prepared != io_ok) return prepared;
 const webcurl_field fields[] = {
 {http_text("Host"), {(const uint8_t *)authority, auth_len}}, {http_text("User-Agent"), http_text(useragent)}, {http_text("Accept"), http_text("*/*")},
 {http_text("Accept-Encoding"), http_text("identity")},       {http_text("Icy-MetaData"), http_text("1")},     {http_text("Connection"), http_text("close")}};
 const webcurl_request request = {.method = http_text("GET"), .target = http_text(url.target), .fields = fields, .field_count = _Countof(fields)};
 const media_web_check check = {stream_xfer_check, context};
 const int64_t deadline = http_deadline(3000);
 const webcurl_result result = web_transfer_open(&url, &request, true, &check, deadline, &context->transfer);
 return result == wc_ok ? io_ok : stream_xfer_status(context, result);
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
static iorc stream_end(streamctx *context, iorc status) {
 http_close(&context->transfer);
 context->terminal = status;
 return status;
}
static bool stream_step(streamctx *context, webcurl_result *result, webcurl_bytes *body) {
 const media_web_check check = {stream_xfer_check, context};
 const int64_t deadline = http_deadline(30000);
 *result = web_transfer_step(context->transfer, &check, deadline, body);
 return true;
}
static iorc http_stream_connect(streamctx *context, outbound_url *url) {
 size_t hops = 0;
 for(;;) {
  iorc status = stream_start(context, url);
  if(status != io_ok) return status;
  webcurl_bytes body;
  webcurl_result result;
  if(!stream_step(context, &result, &body)) return io_failure;
  if(result != wc_headers) return stream_xfer_status(context, result);
  const webcurl_http_head *head = web_transfer_head(context->transfer);
  stream_head info = {};
  if(!stream_read_head(&info, head)) return io_failure;
  if(!http_redirect_status(head->status)) {
   if(head->status != 200) return stream_status_code(head->status);
   if(head->has_length && !head->content_length) return io_failure;
   if(info.hls_mime) return io_no_source;
   context->interval = context->audio_left = info.interval;
   return io_ok;
  }
  outbound_url next;
  status = next_url(&hops, url, (const char *)info.location.data, info.location.len, &next, stream_m3u_url);
  if(status != io_ok) return status;
  http_close(&context->transfer);
  *url = next;
 }
}
static iorc stream_audio(streamctx *context) {
 webcurl_bytes *pending = &context->pending;
 for(;;) {
  if(!pending->len) {
   webcurl_result result;
   if(!stream_step(context, &result, pending)) return stream_end(context, io_failure);
   if(result == wc_done) return stream_end(context, context->interval && (!context->audio_left || context->meta_left) ? io_failure : io_eof);
   if(result != wc_body) {
    const iorc status = stream_xfer_status(context, result);
    if(status == io_timeout && stream_check_op(context) == io_timeout) return status;
    return stream_end(context, status);
   }
  }
  if(!context->interval) return io_ok;
  if(!context->audio_left) {
   context->meta_left = (size_t)pending->data[0] * 16U;
   ++pending->data;
   --pending->len;
   context->audio_left = context->interval;
   continue;
  }
  if(!context->meta_left) return io_ok;
  const size_t skip = context->meta_left < pending->len ? context->meta_left : pending->len;
  pending->data += skip;
  pending->len -= skip;
  context->meta_left -= skip;
 }
}
static iorc http_stream_read(void *opaque, uint8_t *buffer, size_t capacity, size_t *read) {
 streamctx *context = opaque;
 *read = 0;
 iorc status = stream_check_op(context);
 if(status != io_ok || !capacity) return status;
 if(context->input.position < context->replay_size) {
  const size_t offset = (size_t)context->input.position;
  const size_t left = context->replay_size - offset;
  *read = capacity < left ? capacity : left;
  memcpy(buffer, context->replay + offset, *read);
  context->input.position += *read;
  return io_ok;
 }
 if(context->terminal == io_eof) return io_eof;
 status = stream_audio(context);
 if(status != io_ok) return status;
 size_t amount = capacity < context->pending.len ? capacity : context->pending.len;
 if(context->interval && amount > context->audio_left) amount = context->audio_left;
 if(context->replay_size < icy_replay_cap) {
  const size_t left = icy_replay_cap - context->replay_size;
  if(amount > left) amount = left;
  memcpy(context->replay + context->replay_size, context->pending.data, amount);
  context->replay_size += amount;
 }
 context->input.position += amount;
 memcpy(buffer, context->pending.data, amount);
 context->pending.data += amount;
 context->pending.len -= amount;
 if(context->interval) context->audio_left -= amount;
 *read = amount;
 return io_ok;
}
static iorc http_stream_seek(void *opaque, uint64_t position) {
 streamctx *context = opaque;
 const iorc status = stream_check_op(context);
 if(status != io_ok) return status;
 if(position || context->input.position > context->replay_size) return io_no_source;
 context->input.position = 0;
 return io_ok;
}
static iorc http_stream_check(void *opaque) {
 const streamctx *context = opaque;
 return context->terminal == io_eof ? io_ok : context->terminal;
}
static void http_stream_cancel(void *opaque) {
 streamctx *context = opaque;
 context->terminal = io_cancelled;
}
iorc http_stream_open(const char *url, size_t url_length, cancel_token *cancel, uint64_t deadline_mono_ns, media_input **out) {
 *out = nullptr;
 outbound_url parsed = {};
 if(!out_parse_url(url, url_length, &parsed) || stream_m3u_url(&parsed)) return io_no_source;
 streamctx *context = calloc(1, sizeof(*context));
 if(!context) return io_oom;
 static const in_ops operations = {.read = http_stream_read, .seek = http_stream_seek, .check = http_stream_check, .cancel = http_stream_cancel, .destroy = stream_cleanup};
 media_input *input = input_init(&context->input, context, &operations);
 iorc status = in_begin_op(input, cancel, deadline_mono_ns);
 if(status == io_ok) {
  status = http_stream_connect(context, &parsed);
  in_end_op(input);
 }
 if(status == io_ok) *out = input;
 else input_release(input);
 return status;
}
