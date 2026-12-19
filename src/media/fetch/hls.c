// SPDX-License-Identifier: Apache-2.0
#include "hls.h"
#include <stddefer.h>
#include "redirect.h"
#include "ascii.h"
#include "grow.h"
#include "../http/response.h"
#include "http-fetch.h"
#include <stdatomic.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static constexpr uint64_t hlsdur_limit_us = UINT64_C(8'640'000'000'000);
enum { prefetch_ahead, prefetch_awaited, prefetch_abort, prefetch_done };
typedef struct hlssource {
 media_input input;
 outbound_url base;
 web_transfer *connection;
 char connection_host[255UL + 1U];
 uint16_t connection_port;
 HttpReply *manifest;
 HttpReply *body;
 strview init;
 strview *segments;
 uint64_t *end_us;
 size_t count;
 size_t capacity;
 thrd_t prefetch_thread;
 bool prefetch_running;
 size_t prefetch_index;
 atomic_uchar prefetch_state;
 iorc prefetch_status;
 HttpReply *prefetched;
} hlssource;
typedef struct hls_xfer_check {
 hlssource *source;
 bool speculative;
} hls_xfer_check;
static iorc hls_op_check(hlssource *source) { return media_input_check(&source->input); }
static iorc checked_xfer(const hls_xfer_check *check) {
 hlssource *source = check->source;
 if(!check->speculative) return hls_op_check(source);
 const unsigned char state = atomic_load_explicit(&source->prefetch_state, memory_order_acquire);
 if(state == prefetch_abort) return io_cancelled;
 if(state == prefetch_awaited) return hls_op_check(source);
 return io_ok;
}
static webcurl_result transfer_check(const void *opaque) { return http_checked(checked_xfer(opaque)); }
static iorc transfer_status(const hls_xfer_check *check, webcurl_result result) { return http_xfer_error(checked_xfer(check), result); }
static iorc fetch(hlssource *source, outbound_url *target, bool speculative, HttpReply **out) {
 *out = nullptr;
 const hls_xfer_check check_context = {source, speculative};
 const media_web_check check = {transfer_check, &check_context};
 for(unsigned redirects = 0; redirects <= 5; ++redirects) {
  webcurl_url url = {};
  char authority[url_host_max + 8U];
  size_t auth_len;
  const iorc prepared = http_prepare(target, &url, authority, sizeof(authority), &auth_len);
  if(prepared != io_ok) return prepared;
  const webcurl_field fields[] = {
  {http_text("Host"), {(const uint8_t *)authority, auth_len}},
  {http_text("Accept-Encoding"), http_text("identity")},
  {http_text("User-Agent"), http_text(useragent)},
  {http_text("Accept"), http_text("*/*")},
  };
  const webcurl_request request = {.method = http_text("GET"), .target = http_text(url.target), .fields = fields, .field_count = _Countof(fields)};
  const int64_t connect_by = http_deadline(3000), deadline = http_deadline(8000);
  bool reused = web_reusable(source->connection) && source->connection_port == target->port && !strcmp(source->connection_host, target->host);
  if(!reused) http_close(&source->connection);
  webcurl_bytes chunk;
  for(;;) {
   webcurl_result result =
   reused ? web_transfer_restart(source->connection, &request, &check, connect_by) : web_transfer_open(&url, &request, false, &check, connect_by, &source->connection);
   if(result == wc_ok) result = web_transfer_step(source->connection, &check, deadline, &chunk);
   if(result == wc_headers) break;
   const iorc status = transfer_status(&check_context, result);
   http_close(&source->connection);
   if(!reused || status != io_failure) return status;
   reused = false;
  }
  defer if(!*out) http_close(&source->connection);
  const webcurl_http_head *head = web_transfer_head(source->connection);
  if(http_redirect_status(head->status)) {
   webcurl_bytes location;
   outbound_url next;
   if(webcurl_http_find(head, "Location", &location) != 1 || !resolve_redirect(target->value, target->value_length, (const char *)location.data, location.len, &next))
    return io_failure;
   *target = next;
   continue;
  }
  if(head->status != 200) return io_failure;
  for(size_t i = 0; i < head->field_count; ++i) {
   const webcurl_field field = head->fields[i];
   if(http_field_is(field.name, "content-encoding") && !http_field_is(field.value, "identity")) return io_failure;
  }
  HttpReply *response = reply_create(SIZE_MAX);
  if(!response) return io_oom;
  defer if(!*out) reply_free(response);
  for(;;) {
   const webcurl_result result = web_transfer_step(source->connection, &check, deadline, &chunk);
   if(result == wc_done) {
    memcpy(source->connection_host, target->host, target->host_length + 1U);
    source->connection_port = target->port;
    http_complete(&source->connection);
    *out = response;
    return io_ok;
   }
   if(result != wc_body) return transfer_status(&check_context, result);
   if(reply_append_sized(response, chunk.data, chunk.len, 0) != http_reply_ok) return io_oom;
  }
 }
 return io_no_source;
}
static bool duration_us(strview text, uint64_t *out) {
 strview duration = text_split(&text, ',');
 if(!text.data) return false;
 const strview whole = text_split(&duration, '.');
 uint64_t seconds, fraction = 0;
 if(!ascii_uint(whole.data, whole.size, 10, hlsdur_limit_us / 1'000'000, &seconds)) return false;
 if(duration.data) {
  if(duration.size > 6 || !ascii_uint(duration.data, duration.size, 10, 999'999, &fraction)) return false;
  for(size_t digits = duration.size; digits < 6; ++digits) fraction *= 10;
 }
 *out = seconds * 1'000'000 + fraction;
 return *out > 0 && *out <= hlsdur_limit_us;
}
static iorc append_segment(hlssource *source, strview uri, uint64_t duration) {
 uint64_t end;
 if(ckd_add(&end, source->count ? source->end_us[source->count - 1U] : 0, duration) || end > hlsdur_limit_us) return io_no_source;
 if(source->count == source->capacity) {
  size_t capacity = source->capacity;
  strview *segments = grow_array(source->segments, &capacity, source->count + 1U, 16, SIZE_MAX, sizeof(*segments));
  if(!segments) return io_oom;
  source->segments = segments;
  uint64_t *ends = grow_array(source->end_us, &source->capacity, source->count + 1U, 16, SIZE_MAX, sizeof(*ends));
  if(!ends) return io_oom;
  source->end_us = ends;
 }
 source->segments[source->count] = uri;
 source->end_us[source->count++] = end;
 return io_ok;
}
static strview hls_line(strview *rest) {
 strview line = text_split(rest, '\n');
 if(line.size && line.data[line.size - 1U] == '\r') --line.size;
 return line;
}
static iorc parse_manifest(hlssource *source) {
 strview rest = reply_text(source->manifest);
 if(!rest.data || !rest.size || memchr(rest.data, '\0', rest.size)) return io_failure;
 if(!text_is(hls_line(&rest), "#EXTM3U")) return io_no_source;
 uint64_t duration = 0;
 bool end = false;
 while(rest.size) {
  strview line = hls_line(&rest);
  if(!line.size) continue;
  if(end) return io_no_source;
  if(text_take(&line, "#EXT-X-MAP:URI=\"")) {
   if(source->init.data || source->count || line.size <= 1U || line.data[line.size - 1U] != '"' || memchr(line.data, '"', line.size - 1U)) return io_no_source;
   source->init = (strview){line.data, line.size - 1U};
  } else if(text_take(&line, "#EXTINF:")) {
   if(duration || !duration_us(line, &duration)) return io_no_source;
  } else if(text_is(line, "#EXT-X-ENDLIST")) {
   end = true;
  } else if(line.data[0] != '#') {
   if(!duration || !source->init.data) return io_no_source;
   const iorc status = append_segment(source, line, duration);
   if(status != io_ok) return status;
   duration = 0;
  } else if(text_starts(line, "#EXT-X-KEY:") && !text_is(line, "#EXT-X-KEY:METHOD=NONE")) {
   return io_no_source;
  } else if(text_starts(line, "#EXT-X-MAP:") || text_starts(line, "#EXT-X-BYTERANGE:") || text_starts(line, "#EXT-X-DISCONTINUITY") || text_starts(line, "#EXT-X-STREAM-INF:") ||
            text_starts(line, "#EXT-X-I-FRAMES-ONLY") || text_starts(line, "#EXT-X-GAP") || text_starts(line, "#EXT-X-PART:") || text_starts(line, "#EXT-X-SKIP:")) {
   return io_no_source;
  }
 }
 return end && source->count && !duration ? io_ok : io_no_source;
}
static iorc hls_segments(void *opaque, const uint64_t **end_us, size_t *count) {
 hlssource *source = opaque;
 if(!source->manifest) {
  iorc status = fetch(source, &source->base, false, &source->manifest);
  if(status != io_ok) return status;
  status = parse_manifest(source);
  if(status != io_ok) {
   reply_free(source->manifest);
   source->manifest = nullptr;
   free(source->segments);
   free(source->end_us);
   source->segments = nullptr;
   source->end_us = nullptr;
   source->init = (strview){};
   source->count = source->capacity = 0;
   return status;
  }
 }
 *end_us = source->end_us;
 *count = source->count;
 return io_ok;
}
static iorc fetch_segment(hlssource *source, size_t index, bool speculative, HttpReply **out) {
 const strview uri = index == SIZE_MAX ? source->init : source->segments[index];
 outbound_url url;
 if(!resolve_redirect(source->base.value, source->base.value_length, uri.data, uri.size, &url)) return io_no_source;
 return fetch(source, &url, speculative, out);
}
static int prefetch_main(void *opaque) {
 hlssource *source = opaque;
 source->prefetch_status = fetch_segment(source, source->prefetch_index, true, &source->prefetched);
 atomic_store_explicit(&source->prefetch_state, prefetch_done, memory_order_release);
 return 0;
}
static void join_prefetch(hlssource *source, unsigned char state) {
 if(!source->prefetch_running) return;
 atomic_store_explicit(&source->prefetch_state, state, memory_order_release);
 thrd_join(source->prefetch_thread, nullptr);
 source->prefetch_running = false;
}
static void drop_prefetch(hlssource *source) {
 if(source->prefetch_index == SIZE_MAX) return;
 join_prefetch(source, prefetch_abort);
 reply_free(source->prefetched);
 source->prefetched = nullptr;
 source->prefetch_index = SIZE_MAX;
}
static void hls_prefetch(void *opaque, size_t index, bool retain_only) {
 hlssource *source = opaque;
 if(source->prefetch_index != SIZE_MAX && source->prefetch_index != index) drop_prefetch(source);
 if(retain_only || source->prefetch_index != SIZE_MAX || index >= source->count || hls_op_check(source) != io_ok) return;
 source->prefetch_index = index;
 atomic_store_explicit(&source->prefetch_state, prefetch_ahead, memory_order_relaxed);
 source->prefetch_running = thrd_create(&source->prefetch_thread, prefetch_main, source) == thrd_success;
 if(!source->prefetch_running) source->prefetch_index = SIZE_MAX;
}
static iorc take_prefetch(hlssource *source) {
 join_prefetch(source, prefetch_awaited);
 const iorc status = source->prefetch_status;
 source->body = source->prefetched;
 source->prefetched = nullptr;
 source->prefetch_index = SIZE_MAX;
 return status;
}
static iorc hls_segment(void *opaque, size_t index, const uint8_t **data, size_t *size) {
 hlssource *source = opaque;
 *data = nullptr;
 *size = 0;
 if(!source->manifest || (index != SIZE_MAX && index >= source->count)) return io_bad_arg;
 if(source->prefetch_index != SIZE_MAX && source->prefetch_index != index) drop_prefetch(source);
 reply_free(source->body);
 source->body = nullptr;
 iorc status;
 if(source->prefetch_index != SIZE_MAX) {
  status = take_prefetch(source);
  if(status != io_busy && status != io_cancelled) goto done;
  status = hls_op_check(source);
  if(status != io_ok) return status;
 }
 status = fetch_segment(source, index, false, &source->body);
done:
 if(status == io_ok) {
  *data = source->body->data;
  *size = source->body->size;
 }
 return status;
}
static void hls_begin(void *opaque) {
 hlssource *source = opaque;
 if(source->prefetch_running && atomic_load_explicit(&source->prefetch_state, memory_order_acquire) == prefetch_done) join_prefetch(source, prefetch_done);
}
static void hls_free(void *opaque) {
 hlssource *source = opaque;
 drop_prefetch(source);
 http_close(&source->connection);
 reply_free(source->manifest);
 reply_free(source->body);
 free(source->segments);
 free(source->end_us);
 free(source);
}
iorc hls_source_open(const char *url, size_t length, media_input **out) {
 hlssource *source = calloc(1, sizeof(*source));
 if(!source) return io_oom;
 source->prefetch_index = SIZE_MAX;
 atomic_init(&source->prefetch_state, prefetch_ahead);
 if(!out_parse_url(url, length, &source->base)) {
  free(source);
  return io_no_source;
 }
 static const in_ops ops = {.begin_operation = hls_begin, .destroy = hls_free, .segments = hls_segments, .segment = hls_segment, .prefetch_segment = hls_prefetch};
 *out = input_init(&source->input, source, &ops);
 return io_ok;
}
