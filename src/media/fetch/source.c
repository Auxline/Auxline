// SPDX-License-Identifier: Apache-2.0
#include "source.h"
#include "ascii.h"
#include "redirect.h"
#include "http/response.h"
#include "http.h"
#include "http/policy.h"
#include "webcurl.h"
#include <inttypes.h>
#include <stddefer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct httpblock {
 httpreply *body;
 uint64_t start;
} httpblock;
typedef struct httpblocks {
 httpblock blocks[16];
 size_t block_count;
 size_t cached_bytes;
} httpblocks;
typedef struct httprange {
 uint64_t first;
 uint64_t last;
 uint64_t total;
} httprange;
typedef struct httpresp {
 httpreply *body;
 size_t body_limit;
 long status;
 bool initial;
 httprange range;
 uint64_t content_length;
 char *location;
 size_t location_len;
} httpresp;
static void http_blocks_clear(httpblocks *ranges) {
 for(size_t i = 0; i < ranges->block_count; ++i) reply_free(ranges->blocks[i].body);
 *ranges = (httpblocks){};
}
static void cache_evict_last(httpblocks *ranges) {
 httpblock *last = &ranges->blocks[--ranges->block_count];
 ranges->cached_bytes -= last->body->capacity;
 reply_free(last->body);
}
static void promote(httpblocks *ranges, size_t index, httpblock block) {
 if(index) memmove(&ranges->blocks[1], ranges->blocks, index * sizeof(*ranges->blocks));
 ranges->blocks[0] = block;
}
static const uint8_t *http_blocks_find(httpblocks *ranges, uint64_t offset, size_t *available) {
 for(size_t index = 0; index < ranges->block_count; ++index) {
  const httpblock found = ranges->blocks[index];
  if(offset < found.start) continue;
  const uint64_t relative = offset - found.start;
  const size_t block_size = found.body->size;
  if(relative < block_size) {
   *available = block_size - (size_t)relative;
   promote(ranges, index, found);
   return found.body->data + (size_t)relative;
  }
 }
 return nullptr;
}
static void http_blocks_reserve(httpblocks *ranges, size_t bytes) {
 while(ranges->block_count && (ranges->block_count >= 16 || bytes > 320U * 1024U || ranges->cached_bytes > 320U * 1024U - bytes)) cache_evict_last(ranges);
}
static void http_blocks_insert(httpblocks *ranges, httpreply *body, uint64_t start) {
 const size_t bytes = body->capacity;
 http_blocks_reserve(ranges, bytes);
 promote(ranges, ranges->block_count, (httpblock){.body = body, .start = start});
 ++ranges->block_count;
 ranges->cached_bytes += bytes;
}
static bool http_parse_range(const char *value, size_t length, httprange *output) {
 strview range = {value, length};
 if(!text_take_ci(&range, "bytes ")) return false;
 strview total = range;
 strview partial = text_split(&total, '/');
 strview first = text_split(&partial, '-');
 return total.data && partial.data && ascii_uint(first.data, first.size, 10, UINT64_MAX, &output->first) && ascii_uint(partial.data, partial.size, 10, UINT64_MAX, &output->last) &&
        ascii_uint(total.data, total.size, 10, UINT64_MAX, &output->total) && output->first <= output->last && output->last < output->total;
}
static iorc media_read_head(httpresp *response, const webcurl_http_head *head) {
 response->status = (long)head->status;
 if(response->initial && head->status == 200) {
  response->body_limit = SIZE_MAX;
  if(head->has_length) response->content_length = head->content_length;
 }
 const bool redirect = isredirect(response->status);
 bool live = head->icy, mp3 = false;
 for(size_t index = 0; index < head->field_count; ++index) {
  const webcurl_field field = head->fields[index];
  const char *value = (const char *)field.value.data;
  const size_t length = field.value.len;
  if(http_field_is(field.name, "Location")) {
   if(redirect) {
    response->location = malloc(length);
    if(!response->location) return io_failure;
    memcpy(response->location, value, length);
    response->location_len = length;
   }
  } else if(redirect) {
   continue;
  } else if(response->initial && (head->status == 200 || head->status == 206) && text_starts_ci((strview){(const char *)field.name.data, field.name.len}, "icy-")) {
   live = true;
  } else if(response->initial && head->status == 200 && http_field_is(field.name, "Content-Type")) {
   mp3 = text_starts_ci((strview){value, length}, "audio/mpeg") || text_starts_ci((strview){value, length}, "audio/mp3");
  } else if(http_field_is(field.name, "Content-Range")) {
   if(!http_parse_range(value, length, &response->range)) return io_failure;
  } else if(http_field_is(field.name, "Content-Encoding")) {
   if(!http_field_is(field.value, "identity")) return io_failure;
  }
 }
 if(head->status == 206 && !head->chunked && head->has_length && head->content_length <= response->body_limit && response->range.total &&
    head->content_length == response->range.last - response->range.first + 1U) {
  response->content_length = head->content_length;
 }
 if(response->initial && (head->status == 200 || head->status == 206) && (live || (head->status == 200 && !head->has_length && mp3))) return io_no_source;
 return io_ok;
}
static iorc media_write_body(httpresp *response, webcurl_bytes body) {
 if(isredirect(response->status)) return io_ok;
 const size_t hint = response->status == 206 ? (size_t)response->content_length : 0;
 const http_reply_status body_status = reply_add(response->body, body.data, body.len, hint);
 if(body_status == reply_body_limit) return io_no_source;
 return body_status == reply_nomem ? io_oom : io_ok;
}
static constexpr size_t progress_window = 64U * 1024U;
typedef struct httpctx {
 media_input input;
 web_transfer *connection;
 outbound_url url;
 uint64_t pending_first;
 size_t pending_size, progress;
 uint64_t total;
 uint64_t expected_size;
 uint8_t *pending_window;
 int64_t budget_ms;
 bool progressive;
 bool immutable;
 bool random_access;
 iorc failure_status;
 httpblocks ranges;
} httpctx;
static iorc source_check_op(const httpctx *context) { return iocheck(&context->input); }
static webcurl_result srccheck(const void *opaque) { return http_checked(source_check_op(opaque)); }
static iorc srcstatus(httpctx *context, webcurl_result result) { return http_xfer_error(source_check_op(context), result); }
static void pause_transfer(httpctx *context, int64_t deadline) {
 const int64_t now = webcurl_now_ms();
 context->budget_ms = now < deadline ? deadline - now : 0;
 xferdone(context->connection);
}
static bool requested_range(const httpctx *context, const httprange *range, uint64_t first, uint64_t last) {
 const uint64_t total = context->total ? context->total : context->expected_size;
 return range->first == first && range->last <= last && (!total || range->total == total);
}
static iorc http_transfer(httpctx *context, httpresp *response, uint64_t first, uint64_t last) {
 webcurl_url url = {};
 char authority[url_host_max + 8U];
 size_t auth_len;
 const iorc prepared = http_prepare(&context->url, &url, authority, sizeof(authority), &auth_len);
 if(prepared != io_ok) return prepared;
 char range[2U * 20U + sizeof("bytes=-")];
 const int range_length = snprintf(range, sizeof(range), "bytes=%" PRIu64 "-%" PRIu64, first, last);
 webcurl_field fields[6] = {
 {http_text("Host"), {(const uint8_t *)authority, auth_len}},
 {http_text("Range"), {(const uint8_t *)range, (size_t)range_length}},
 {http_text("Accept-Encoding"), http_text("identity")},
 };
 size_t count = 3;
 if(response->initial) fields[count++] = (webcurl_field){http_text("Icy-MetaData"), http_text("1")};
 fields[count++] = (webcurl_field){http_text("User-Agent"), http_text(useragent)};
 fields[count++] = (webcurl_field){http_text("Accept"), http_text("*/*")};
 const webcurl_request request = {.method = http_text("GET"), .target = http_text(url.target), .fields = fields, .field_count = count};
 const media_web_check check = {srccheck, context};
 int64_t connect_by = http_deadline(3000), deadline = http_deadline(8000);
 bool reused = web_reusable(context->connection);
 if(!reused) http_close(&context->connection);
 webcurl_bytes body;
 for(;;) {
  webcurl_result result =
  reused ? xferretry(context->connection, &request, &check, connect_by) : xferopen(&url, &request, response->initial, &check, connect_by, &context->connection);
  if(result != wc_ok) return srcstatus(context, result);
  result = xferstep(context->connection, &check, deadline, &body);
  if(result == wc_headers) break;
  const iorc status = srcstatus(context, result);
  if(!reused || status != io_failure) return status;
  http_close(&context->connection);
  reused = false;
 }
 iorc status = media_read_head(response, xferhead(context->connection));
 if(status != io_ok) return status;
 if(context->progressive && response->status == 206 && response->content_length && requested_range(context, &response->range, first, last)) {
  if(!context->pending_window) context->pending_window = malloc(progress_window);
  if(!context->pending_window) return io_oom;
  http_blocks_reserve(&context->ranges, progress_window);
  context->total = response->range.total;
  context->random_access = true;
  context->pending_first = first;
  context->pending_size = (size_t)response->content_length;
  context->progress = 0;
  pause_transfer(context, deadline);
  return io_ok;
 }
 if(!isredirect(response->status)) {
  if(response->status >= 300) return io_ok;
  response->body = reply_create(response->body_limit);
  if(!response->body) return io_oom;
 }
 for(;;) {
  const webcurl_result result = xferstep(context->connection, &check, deadline, &body);
  if(result == wc_done) {
   http_complete(&context->connection);
   return io_ok;
  }
  if(result != wc_body) return srcstatus(context, result);
  status = media_write_body(response, body);
  if(status != io_ok) return status;
  deadline = http_deadline(8000);
 }
}
static iorc http_source_fail(httpctx *context, iorc status) {
 if(status != io_cancelled && status != io_timeout && status != io_busy) context->failure_status = status;
 return status;
}
static iorc http_src_pending(httpctx *context, uint8_t *buffer, size_t capacity, size_t *read) {
 const media_web_check check = {srccheck, context};
 const uint64_t first = context->pending_first;
 int64_t deadline = -1;
 iorc status = io_failure;
 for(;;) {
  if(read && context->input.position >= first && context->input.position - first < context->progress) {
   const size_t offset = (size_t)(context->input.position - first);
   const size_t available = context->progress - offset;
   if(available > progress_window) break;
   const size_t amount = capacity < available ? capacity : available;
   const size_t ring_offset = offset % progress_window;
   const size_t before_wrap = progress_window - ring_offset;
   const size_t first_copy = amount < before_wrap ? amount : before_wrap;
   memcpy(buffer, context->pending_window + ring_offset, first_copy);
   if(first_copy != amount) memcpy(buffer + first_copy, context->pending_window, amount - first_copy);
   context->input.position += amount;
   *read = amount;
   if(deadline >= 0) pause_transfer(context, deadline);
   return io_ok;
  }
  if(deadline < 0) {
   deadline = http_deadline(context->budget_ms);
   if(context->budget_ms <= 0) {
    status = io_timeout;
    break;
   }
  }
  webcurl_bytes bytes;
  const webcurl_result result = xferstep(context->connection, &check, deadline, &bytes);
  if(result == wc_body) {
   const uint64_t left = context->pending_size - context->progress;
   if(!bytes.len || bytes.len > left || bytes.len > progress_window) break;
   const size_t offset = context->progress % progress_window;
   const size_t before_wrap = progress_window - offset;
   const size_t first_copy = bytes.len < before_wrap ? bytes.len : before_wrap;
   memcpy(context->pending_window + offset, bytes.data, first_copy);
   if(first_copy != bytes.len) memcpy(context->pending_window, bytes.data + first_copy, bytes.len - first_copy);
   context->progress += bytes.len;
   deadline = http_deadline(8000);
   continue;
  } else if(result == wc_done) {
   if(context->progress == context->pending_size) {
    http_complete(&context->connection);
    status = io_ok;
   }
  } else {
   status = srcstatus(context, result);
  }
  break;
 }
 context->pending_size = 0;
 if(status != io_ok) http_close(&context->connection);
 return status == io_ok ? status : http_source_fail(context, status);
}
static iorc status_error(long status) { return status >= 400 && status < 500 && status != 408 && status != 412 && status != 416 && status != 429 ? io_no_source : io_failure; }
static bool http_same_origin(const outbound_url *left, const outbound_url *right) {
 return left->https == right->https && left->port == right->port && left->host_length == right->host_length && ascii_eq(left->host, right->host, left->host_length);
}
static iorc http_source_fetch(httpctx *context, uint64_t first, uint64_t limit) {
 size_t hops = 0;
 iorc result;
 if(context->failure_status != io_ok) return context->failure_status;
 if(context->total) {
  if(first >= context->total) return http_source_fail(context, io_failure);
  if(limit > context->total - first) limit = context->total - first;
 }
 const uint64_t last = first + limit - 1;
 for(;;) {
  result = source_check_op(context);
  if(result != io_ok) break;
  httpresp response = {.body_limit = (size_t)limit, .initial = !context->total};
  defer {
   free(response.location);
   reply_free(response.body);
  }
  result = http_transfer(context, &response, first, last);
  if(result != io_ok || context->pending_size) break;
  result = io_failure;
  if(isredirect(response.status)) {
   if(!response.location) {
    result = io_no_source;
    break;
   }
   outbound_url resolved;
   result = next_url(&hops, &context->url, response.location, response.location_len, &resolved, nullptr);
   if(result != io_ok) break;
   if(!http_same_origin(&context->url, &resolved)) http_close(&context->connection);
   context->url = resolved;
   continue;
  }
  if(response.status >= 300) {
   result = status_error(response.status);
   break;
  }
  const size_t reply_body_size = response.body->size;
  if(response.status == 200 && response.initial && !response.range.total && reply_body_size && (!response.content_length || response.content_length == reply_body_size)) {
   if(context->expected_size && reply_body_size != context->expected_size) break;
   context->total = reply_body_size;
  } else if(response.status == 206 && response.range.total) {
   if(!requested_range(context, &response.range, first, last) || response.range.last - response.range.first + 1U != reply_body_size) break;
   context->total = response.range.total;
  } else {
   result = io_no_source;
   break;
  }
  context->random_access = response.status == 206 || reply_body_size <= 2U * 1024U * 1024U;
  http_blocks_insert(&context->ranges, response.body, first);
  response.body = nullptr;
  result = io_ok;
  break;
 }
 if(result != io_ok) http_close(&context->connection);
 return result == io_ok ? result : http_source_fail(context, result);
}
static iorc httpsrc_get(httpctx *context) {
 uint64_t initial_limit = 65536;
 if(context->failure_status != io_ok) return context->failure_status;
 if(context->total) return io_ok;
 if(context->expected_size && context->expected_size < initial_limit) initial_limit = context->expected_size;
 return http_source_fetch(context, 0, initial_limit);
}
static const uint8_t *http_pending_view(const httpctx *context, size_t *size) {
 const uint64_t first = context->pending_first;
 const size_t received = context->progress;
 if(!context->pending_size || context->ranges.block_count || context->input.position < first) return nullptr;
 const uint64_t offset = context->input.position - first;
 if(offset >= received) return nullptr;
 const size_t available = received - (size_t)offset;
 const size_t start = (size_t)offset % progress_window;
 if(available > progress_window) return nullptr;
 *size = available < progress_window - start ? available : progress_window - start;
 return context->pending_window + start;
}
static const uint8_t *http_source_borrow(void *opaque, size_t *available) {
 httpctx *context = opaque;
 if(!context->random_access) return nullptr;
 if(context->ranges.block_count) return http_blocks_find(&context->ranges, context->input.position, available);
 return http_pending_view(context, available);
}
static iorc http_source_read(void *opaque, uint8_t *buffer, size_t capacity, size_t *read) {
 httpctx *context = opaque;
 const uint8_t *data;
 size_t available;
 size_t amount;
 *read = 0;
 iorc status;
 if(!context->total) {
  status = httpsrc_get(context);
  if(status != io_ok) return status;
 }
 if(context->input.position >= context->total) return io_eof;
 data = http_pending_view(context, &available);
 if(data && capacity <= available) {
  context->input.position += capacity;
  if(capacity == 2) memcpy(buffer, data, 2);
  else memcpy(buffer, data, capacity);
  *read = capacity;
  return io_ok;
 }
 while(!(data = http_blocks_find(&context->ranges, context->input.position, &available))) {
  if(context->pending_size) {
   const uint64_t first = context->pending_first;
   const size_t received = context->progress;
   const size_t oldest = received > progress_window ? received - progress_window : 0;
   if(context->input.position >= first + oldest && context->input.position < first + context->pending_size) {
    status = http_src_pending(context, buffer, capacity, read);
    if(status != io_ok || *read) return status;
   } else if(received == context->pending_size) {
    status = http_src_pending(context, nullptr, 0, nullptr);
    if(status != io_ok) return status;
   } else {
    http_close(&context->connection);
    context->pending_size = 0;
   }
   continue;
  }
  const bool first_jump =
  context->immutable && context->ranges.block_count == 1 && !context->ranges.blocks[0].start && context->input.position > 65536 && context->ranges.blocks[0].body->size == 65536;
  uint64_t limit = first_jump ? UINT64_C(196'608) : UINT64_C(262'144);
  if(context->ranges.block_count < 16 && context->ranges.cached_bytes <= 320U * 1024U - (size_t)limit) {
   for(size_t index = 0; index < context->ranges.block_count; ++index) {
    if(context->ranges.blocks[index].start > context->input.position) {
     const uint64_t gap = context->ranges.blocks[index].start - context->input.position;
     if(gap < limit) limit = gap;
    }
   }
  }
  status = http_source_fetch(context, context->input.position, limit);
  if(status != io_ok) return status;
  if(!context->pending_size) {
   const httpreply *body = context->ranges.blocks[0].body;
   data = body->data;
   available = body->size;
   break;
  }
 }
 amount = capacity < available ? capacity : available;
 memcpy(buffer, data, amount);
 context->input.position += (uint64_t)amount;
 *read = amount;
 return io_ok;
}
static iorc source_ready(httpctx *context) {
 if(context->failure_status != io_ok) return context->failure_status;
 const iorc status = source_check_op(context);
 return status == io_ok ? httpsrc_get(context) : status;
}
static iorc http_source_seek(void *opaque, uint64_t position) {
 httpctx *context = opaque;
 const iorc status = source_ready(context);
 if(status != io_ok) return status;
 if(!context->random_access) return io_no_source;
 if(position > context->total) return io_failure;
 context->input.position = position;
 return io_ok;
}
static bool http_src_can_seek(const void *opaque) {
 const httpctx *context = opaque;
 return context->failure_status == io_ok && context->random_access;
}
static iorc http_source_size(void *opaque, uint64_t *size) {
 httpctx *context = opaque;
 const iorc status = source_ready(context);
 if(status == io_ok) *size = context->total;
 return status;
}
static iorc http_source_check(void *opaque) {
 const httpctx *context = opaque;
 return context->failure_status;
}
static void http_source_free(void *opaque) {
 httpctx *context = opaque;
 http_close(&context->connection);
 http_blocks_clear(&context->ranges);
 free(context->pending_window);
 free(context);
}
iorc http_source_open(strview url, uint64_t expected_size, bool immutable, bool progressive, media_input **out) {
 static const in_ops operations = {
 .read = http_source_read,
 .borrow = http_source_borrow,
 .seek = http_source_seek,
 .can_seek = http_src_can_seek,
 .size = http_source_size,
 .check = http_source_check,
 .destroy = http_source_free,
 };
 *out = nullptr;
 httpctx *context = calloc(1, sizeof(*context));
 if(!context) return io_oom;
 context->progressive = progressive;
 context->expected_size = expected_size;
 if(!out_parse_url(url.data, url.size, &context->url)) {
  free(context);
  return io_no_source;
 }
 context->immutable = immutable && expected_size && context->url.https;
 *out = input_init(&context->input, context, &operations);
 return io_ok;
}
