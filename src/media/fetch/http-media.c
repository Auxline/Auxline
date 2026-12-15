// SPDX-License-Identifier: Apache-2.0
#include "http-media.h"
#include "ascii.h"
#include "http-blocks.h"
#include "http-reply.h"
#include "redirect.h"
#include "http-stream.h"
#include "../http/response.h"
#include "../http/icy-stream.h"
#include "http-fetch.h"
#include <inttypes.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static constexpr size_t progress_window = 64U * 1024U;
typedef struct httpctx {
 media_input *input;
 web_transfer *connection;
 outbound_url url;
 httpresp response;
 uint64_t position;
 uint64_t total;
 uint64_t expected_size;
 uint8_t *pending_window;
 int64_t budget_ms;
 bool pending;
 bool progressive;
 bool want_size_known;
 bool immutable;
 bool size_known;
 bool random_access;
 bool failed;
 iorc failure_status;
 httpblocks ranges;
} httpctx;
static iorc source_check_op(httpctx *context) { return media_input_check(context->input); }
static webcurl_result src_transfer_check(void *opaque) { return http_checked(source_check_op(opaque)); }
static iorc src_transfer_status(httpctx *context, webcurl_result result) { return http_xfer_error(source_check_op(context), result); }
static int64_t body_deadline(int64_t deadline) {
 const int64_t now = webcurl_now_ms();
 int64_t next;
 return now >= 0 && !ckd_add(&next, now, 8000) ? next : deadline;
}
static iorc http_transfer(httpctx *context, uint64_t first, uint64_t last) {
 const bool initial = !context->size_known && first == 0;
 webcurl_url url = {};
 char authority[url_host_max + 8U];
 size_t auth_len;
 const iorc prepared = http_prepare(&context->url, &url, authority, sizeof(authority), &auth_len);
 if(prepared != io_ok) return prepared;
 char range[2U * 20U + sizeof("bytes=-")];
 const int range_length = snprintf(range, sizeof(range), "bytes=%" PRIu64 "-%" PRIu64, first, last);
 if(range_length < 0 || (size_t)range_length >= sizeof(range)) return io_failure;
 webcurl_field fields[6] = {
 {http_text("Host"), {(const uint8_t *)authority, auth_len}},
 {http_text("Range"), {(const uint8_t *)range, (size_t)range_length}},
 {http_text("Accept-Encoding"), http_text("identity")},
 };
 size_t count = 3;
 if(initial) fields[count++] = (webcurl_field){http_text("Icy-MetaData"), http_text("1")};
 fields[count++] = (webcurl_field){http_text("User-Agent"), http_text(useragent)};
 fields[count++] = (webcurl_field){http_text("Accept"), http_text("*/*")};
 const webcurl_request request = {.method = http_text("GET"), .target = http_text(url.target), .fields = fields, .field_count = count};
 const media_web_check check = {src_transfer_check, context};
 const int64_t now = webcurl_now_ms();
 int64_t deadline, connect_by;
 if(now < 0 || ckd_add(&deadline, now, 8000) || ckd_add(&connect_by, now, 3000)) return io_failure;
 bool reused = web_reusable(context->connection);
 if(!reused) http_close(&context->connection);
 iorc status = io_failure;
 for(;;) {
  bool busy;
  webcurl_result result = reused ? web_transfer_restart(context->connection, &request, &check, connect_by, &busy)
                                 : web_transfer_open(&url, &request, initial, UINT64_MAX, &check, connect_by, &busy, &context->connection);
  if(result != wc_ok) {
   status = busy ? io_busy : src_transfer_status(context, result);
   http_close(&context->connection);
   break;
  }
  bool retry = false;
  for(;;) {
   webcurl_bytes body;
   result = web_transfer_step(context->connection, &check, deadline, &body);
   if(result == wc_headers) {
    if(!media_read_head(&context->response, web_transfer_head(context->connection))) break;
    if(context->response.body_exceeded) {
     status = io_no_source;
     break;
    }
    const httpresp *response = &context->response;
    if(context->progressive && response->status == 206 && response->length_seen && response->range.first == first && response->range.last <= last &&
       (!context->size_known || response->range.total == context->total) && (!context->want_size_known || response->range.total == context->expected_size)) {
     if(!context->pending_window) context->pending_window = malloc(progress_window);
     if(!context->pending_window) {
      status = io_oom;
      break;
     }
     http_blocks_reserve(&context->ranges, progress_window);
     context->total = response->range.total;
     context->size_known = true;
     context->random_access = true;
     const int64_t accepted_at = webcurl_now_ms();
     context->budget_ms = accepted_at >= 0 && accepted_at < deadline ? deadline - accepted_at : 0;
     context->pending = true;
     web_transfer_finish(context->connection);
     return io_ok;
    }
    if(context->response.status >= 300 && !http_redirect_status(context->response.status)) {
     status = io_ok;
     break;
    }
   } else if(result == wc_body) {
    status = media_write_body(&context->response, body);
    if(status != io_ok) break;
    deadline = body_deadline(deadline);
   } else if(result == wc_done) {
    status = context->response.headers_done ? io_ok : io_failure;
    break;
   } else {
    status = src_transfer_status(context, result);
    retry = reused && !context->response.headers_done && status == io_failure;
    break;
   }
  }
  if(status == io_ok && result == wc_done && web_reusable(context->connection)) {
   web_transfer_finish(context->connection);
  } else {
   http_close(&context->connection);
  }
  if(!retry) break;
  reused = false;
 }
 return status;
}
static iorc http_source_fail(httpctx *context, iorc status) {
 if(status != io_cancelled && status != io_timeout && status != io_busy) {
  context->failed = true;
  context->failure_status = status;
 }
 return status;
}
static iorc http_src_pending(httpctx *context, uint8_t *buffer, size_t capacity, size_t *read) {
 const media_web_check check = {src_transfer_check, context};
 httpresp *response = &context->response;
 const uint64_t first = response->range.first;
 int64_t deadline = -1;
 iorc status = io_failure;
 for(;;) {
  if(read && context->position >= first && context->position - first < response->progress) {
   const size_t offset = (size_t)(context->position - first);
   const size_t available = response->progress - offset;
   if(available > progress_window) break;
   const size_t amount = capacity < available ? capacity : available;
   const size_t ring_offset = offset % progress_window;
   const size_t before_wrap = progress_window - ring_offset;
   const size_t first_copy = amount < before_wrap ? amount : before_wrap;
   memcpy(buffer, context->pending_window + ring_offset, first_copy);
   if(first_copy != amount) memcpy(buffer + first_copy, context->pending_window, amount - first_copy);
   context->position += amount;
   *read = amount;
   if(deadline >= 0) {
    const int64_t now = webcurl_now_ms();
    context->budget_ms = now >= 0 && now < deadline ? deadline - now : 0;
    web_transfer_finish(context->connection);
   }
   return io_ok;
  }
  if(deadline < 0) {
   const int64_t now = webcurl_now_ms();
   if(now < 0 || ckd_add(&deadline, now, context->budget_ms)) break;
   if(context->budget_ms <= 0) {
    status = io_timeout;
    break;
   }
   if(!web_take_slot(context->connection)) return io_busy;
  }
  webcurl_bytes bytes;
  const webcurl_result result = web_transfer_step(context->connection, &check, deadline, &bytes);
  if(result == wc_body) {
   const uint64_t left = response->content_length - response->progress;
   if(!bytes.len || bytes.len > left || bytes.len > progress_window) break;
   const size_t offset = response->progress % progress_window;
   const size_t before_wrap = progress_window - offset;
   const size_t first_copy = bytes.len < before_wrap ? bytes.len : before_wrap;
   memcpy(context->pending_window + offset, bytes.data, first_copy);
   if(first_copy != bytes.len) memcpy(context->pending_window, bytes.data + first_copy, bytes.len - first_copy);
   response->progress += bytes.len;
   deadline = body_deadline(deadline);
   continue;
  } else if(result == wc_done) {
   if(response->progress == response->content_length) {
    if(web_reusable(context->connection)) web_transfer_finish(context->connection);
    else http_close(&context->connection);
    status = io_ok;
   }
  } else {
   status = src_transfer_status(context, result);
  }
  break;
 }
 context->pending = false;
 if(status != io_ok) http_close(&context->connection);
 media_release_body(response);
 return status == io_ok ? status : http_source_fail(context, status);
}
static iorc status_error(long status) { return status >= 400 && status < 500 && status != 408 && status != 412 && status != 416 && status != 429 ? io_no_source : io_failure; }
static bool http_same_origin(const outbound_url *left, const outbound_url *right) {
 return left->https == right->https && left->port == right->port && left->host_length == right->host_length && ascii_eq(left->host, right->host, left->host_length);
}
static void http_src_cleanup(httpctx *context) {
 http_close(&context->connection);
 media_release_body(&context->response);
 clear_location(&context->response);
 http_blocks_clear(&context->ranges);
 free(context->pending_window);
 context->pending_window = nullptr;
}
static iorc http_source_fetch(httpctx *context, uint64_t first, uint64_t limit) {
 redirects history = {};
 size_t redirects_dropped_total = 0;
 iorc result = io_failure;
 HttpReply *body_view = nullptr;
 uint64_t last;
 if(context->failed) return context->failure_status;
 if(!limit) return http_source_fail(context, io_bad_arg);
 if(context->size_known) {
  if(first >= context->total) return http_source_fail(context, io_failure);
  if(limit > context->total - first) limit = context->total - first;
 }
 uint64_t extent;
 if(limit > (uint64_t)SIZE_MAX || ckd_sub(&extent, limit, 1) || ckd_add(&last, first, extent)) return http_source_fail(context, io_bad_arg);
 for(;;) {
  result = source_check_op(context);
  if(result != io_ok) goto cleanup;
  http_media_reset(&context->response, (size_t)limit, !context->size_known, (64UL * 1024UL) - redirects_dropped_total);
  if(!context->response.body) {
   result = http_source_fail(context, io_oom);
   goto cleanup;
  }
  result = http_transfer(context, first, last);
  if(result != io_ok || context->pending) goto cleanup;
  if(!context->response.headers_done || !context->response.status) {
   result = http_source_fail(context, io_failure);
   goto cleanup;
  }
  if(http_redirect_status(context->response.status)) {
   if(!context->response.location) {
    result = http_source_fail(context, io_no_source);
    goto cleanup;
   }
   if(!history.count && !save_url(&history, &context->url)) {
    http_src_cleanup(context);
    result = http_source_fail(context, io_oom);
    goto cleanup;
   }
   outbound_url resolved;
   result = next_url(&history, &context->url, context->response.location, context->response.location_len, &resolved, nullptr);
   if(result != io_ok) goto cleanup;
   if(!http_same_origin(&context->url, &resolved)) http_close(&context->connection);
   redirects_dropped_total += context->response.redirect_discarded;
   context->url = resolved;
   continue;
  }
  if(context->response.status >= 300) {
   result = http_source_fail(context, status_error(context->response.status));
   goto cleanup;
  }
  body_view = context->response.body;
  if(!body_view) {
   result = http_source_fail(context, io_failure);
   goto cleanup;
  }
  context->response.body = nullptr;
  const size_t reply_body_size = body_view->size;
  if(context->response.status == 200 && !context->size_known && !context->response.range_seen && reply_body_size &&
     (!context->response.length_seen || context->response.content_length == (uint64_t)reply_body_size)) {
   context->total = (uint64_t)reply_body_size;
  } else if(context->response.status == 206 && context->response.range_seen) {
   const httprange returned = context->response.range;
   const uint64_t body_size = (uint64_t)reply_body_size;
   const uint64_t maximum_last = returned.total - 1U < last ? returned.total - 1U : last;
   if(returned.first != first || returned.last > maximum_last || (context->size_known && returned.total != context->total) || returned.last - returned.first + 1U != body_size) {
    result = http_source_fail(context, io_failure);
    goto cleanup;
   }
   context->total = returned.total;
  } else {
   result = http_source_fail(context, io_no_source);
   goto cleanup;
  }
  if(context->want_size_known && context->total != context->expected_size) {
   result = http_source_fail(context, io_failure);
   goto cleanup;
  }
  context->random_access = context->response.status == 206 || (context->response.status == 200 && reply_body_size <= (2UL * 1024UL * 1024UL));
  context->size_known = true;
  http_blocks_insert(&context->ranges, body_view, first);
  body_view = nullptr;
  result = io_ok;
  goto cleanup;
 }
cleanup:
 if(result != io_ok) http_close(&context->connection);
 reply_free(body_view);
 clear_location(&context->response);
 free_urls(&history);
 return result == io_ok || context->failed ? result : http_source_fail(context, result);
}
static iorc http_src_ensure(httpctx *context) {
 uint64_t initial_limit = 65536;
 if(context->failed) return context->failure_status;
 if(context->size_known) return io_ok;
 if(context->want_size_known && context->expected_size < initial_limit) initial_limit = context->expected_size;
 return http_source_fetch(context, 0, initial_limit);
}
static const uint8_t *http_source_borrow(void *opaque, size_t count) {
 httpctx *context = opaque;
 const uint64_t first = context->response.range.first;
 const size_t received = context->response.progress;
 if(!context->pending || context->ranges.block_count || context->position < first) return nullptr;
 const uint64_t offset = context->position - first;
 if(offset >= received) return nullptr;
 const size_t available = received - (size_t)offset;
 const size_t start = (size_t)offset % progress_window;
 if(available > progress_window || count > available || count > progress_window - start) return nullptr;
 context->position += count;
 return context->pending_window + start;
}
static iorc http_source_read(void *opaque, uint8_t *buffer, size_t capacity, size_t *read) {
 httpctx *context = opaque;
 const uint8_t *data;
 size_t available;
 size_t amount;
 *read = 0;
 iorc status;
 if(!context->size_known) {
  status = http_src_ensure(context);
  if(status != io_ok) return status;
 }
 if(context->position >= context->total) return io_eof;
 data = http_source_borrow(context, capacity);
 if(data) {
  if(capacity == 2) memcpy(buffer, data, 2);
  else memcpy(buffer, data, capacity);
  *read = capacity;
  return io_ok;
 }
 while(!(data = http_blocks_find(&context->ranges, context->position, &available))) {
  if(context->pending) {
   const httprange range = context->response.range;
   const size_t received = context->response.progress;
   const size_t oldest = received > progress_window ? received - progress_window : 0;
   if(context->position >= range.first + oldest && context->position <= range.last) {
    status = http_src_pending(context, buffer, capacity, read);
    if(status != io_ok || *read) return status;
   } else if(received == context->response.content_length) {
    status = http_src_pending(context, nullptr, 0, nullptr);
    if(status != io_ok) return status;
   } else {
    http_close(&context->connection);
    media_release_body(&context->response);
    context->pending = false;
   }
   continue;
  }
  const bool first_jump =
  context->immutable && context->ranges.block_count == 1 && !context->ranges.blocks[0].start && context->position > 65536 && context->ranges.blocks[0].body->size == 65536;
  uint64_t limit = first_jump ? UINT64_C(196'608) : UINT64_C(262'144);
  if(context->ranges.block_count < 16 && context->ranges.cached_bytes <= 320U * 1024U - (size_t)limit) {
   for(size_t index = 0; index < context->ranges.block_count; ++index) {
    if(context->ranges.blocks[index].start > context->position) {
     const uint64_t gap = context->ranges.blocks[index].start - context->position;
     if(gap < limit) limit = gap;
    }
   }
  }
  status = http_source_fetch(context, context->position, limit);
  if(status != io_ok) return status;
  if(!context->pending) {
   const HttpReply *body = context->ranges.blocks[0].body;
   data = body->data;
   available = body->size;
   break;
  }
 }
 amount = capacity < available ? capacity : available;
 memcpy(buffer, data, amount);
 context->position += (uint64_t)amount;
 *read = amount;
 return io_ok;
}
static iorc source_ready(httpctx *context) {
 if(context->failed) return context->failure_status;
 const iorc status = source_check_op(context);
 return status == io_ok ? http_src_ensure(context) : status;
}
static iorc http_source_seek(void *opaque, uint64_t position) {
 httpctx *context = opaque;
 const iorc status = source_ready(context);
 if(status != io_ok) return status;
 if(!context->random_access) return io_no_source;
 if(position > context->total) return io_failure;
 context->position = position;
 return io_ok;
}
static bool http_src_can_seek(const void *opaque) {
 const httpctx *context = opaque;
 return !context->failed && context->random_access;
}
static iorc http_source_tell(void *opaque, uint64_t *position) {
 httpctx *context = opaque;
 iorc status;
 if(context->failed) return context->failure_status;
 status = source_check_op(context);
 if(status != io_ok) return status;
 *position = context->position;
 return io_ok;
}
static iorc http_source_size(void *opaque, uint64_t *size, bool *known) {
 httpctx *context = opaque;
 *size = 0;
 *known = false;
 const iorc status = source_ready(context);
 if(status != io_ok) return status;
 *size = context->total;
 *known = true;
 return io_ok;
}
static iorc http_source_check(void *opaque) {
 const httpctx *context = opaque;
 return context->failed ? context->failure_status : io_ok;
}
static void http_source_free(void *opaque) {
 httpctx *context = opaque;
 http_src_cleanup(context);
 free(context);
}
iorc http_source_open(const char *url, size_t url_length, bool want_size_known, uint64_t expected_size, bool immutable, bool progressive, media_input **out) {
 const in_ops operations = {
 .read = http_source_read,
 .borrow = progressive ? http_source_borrow : nullptr,
 .seek = http_source_seek,
 .can_seek = http_src_can_seek,
 .tell = http_source_tell,
 .size = http_source_size,
 .check = http_source_check,
 .destroy = http_source_free,
 };
 httpctx *context;
 iorc status;
 *out = nullptr;
 if(!url_length || url_length > url_max_bytes || (want_size_known && !expected_size)) return io_bad_arg;
 context = calloc(1, sizeof(*context));
 if(!context) return io_oom;
 context->want_size_known = want_size_known;
 context->progressive = progressive;
 context->expected_size = expected_size;
 context->failure_status = io_failure;
 if(!out_parse_url(url, url_length, &context->url)) {
  free(context);
  return io_no_source;
 }
 context->immutable = immutable && want_size_known && context->url.https;
 status = input_create(context, &operations, out);
 if(status != io_ok) {
  http_source_free(context);
  return status;
 }
 context->input = *out;
 return io_ok;
}
iorc hls_src_open(const char *url, size_t url_length, cancel_token *cancel, uint64_t deadline_mono_ns, media_input **out) {
 size_t meta_interval = 0;
 media_input *source = nullptr;
 iorc status;
 *out = nullptr;
 status = stream_src_open(url, url_length, cancel, deadline_mono_ns, &meta_interval, &source);
 if(status != io_ok) return status;
 status = icy_input_open(source, meta_interval, out);
 input_release(source);
 return status;
}
