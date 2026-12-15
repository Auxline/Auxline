// SPDX-License-Identifier: Apache-2.0
#include "hls.h"
#include "redirect.h"
#include "ascii.h"
#include "../http/response.h"
#include "http-fetch.h"
#include <stdatomic.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static constexpr uint64_t hlsdur_limit_us = UINT64_C(8'640'000'000'000);
typedef struct hlssource {
 media_input *input;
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
 bool prefetch_pending;
 size_t prefetch_index;
 atomic_bool prefetch_abort;
 atomic_bool prefetch_awaited;
 atomic_bool prefetch_done;
 iorc prefetch_status;
 HttpReply *prefetched;
} hlssource;
typedef struct hls_xfer_check {
 hlssource *source;
 bool speculative;
} hls_xfer_check;
static iorc hls_op_check(hlssource *source) { return media_input_check(source->input); }
static iorc checked_xfer(const hls_xfer_check *check) {
 hlssource *source = check->source;
 if(!check->speculative) return hls_op_check(source);
 if(atomic_load_explicit(&source->prefetch_abort, memory_order_acquire)) return io_cancelled;
 if(atomic_load_explicit(&source->prefetch_awaited, memory_order_acquire)) return hls_op_check(source);
 return io_ok;
}
static webcurl_result transfer_check(void *opaque) { return http_checked(checked_xfer(opaque)); }
static iorc transfer_status(const hls_xfer_check *check, webcurl_result result) { return http_xfer_error(checked_xfer(check), result); }
static iorc fetch(hlssource *source, outbound_url *target, size_t limit, bool speculative, HttpReply **out) {
 *out = nullptr;
 for(unsigned redirects = 0; redirects <= 5; ++redirects) {
  webcurl_url url = {};
  char authority[url_host_max + 8U];
  size_t auth_len;
  if(!target->https) return io_no_source;
  const iorc prepared = http_prepare(target, &url, authority, sizeof(authority), &auth_len);
  if(prepared != io_ok) return prepared;
  const webcurl_field fields[] = {
  {http_text("Host"), {(const uint8_t *)authority, auth_len}},
  {http_text("Accept-Encoding"), http_text("identity")},
  {http_text("User-Agent"), http_text(useragent)},
  {http_text("Accept"), http_text("*/*")},
  };
  const webcurl_request request = {.method = http_text("GET"), .target = http_text(url.target), .fields = fields, .field_count = _Countof(fields)};
  hls_xfer_check check_context = {source, speculative};
  const media_web_check check = {transfer_check, &check_context};
  const int64_t now = webcurl_now_ms();
  int64_t connect_by, deadline;
  if(now < 0 || ckd_add(&connect_by, now, 3000) || ckd_add(&deadline, now, 8000)) return io_failure;
  bool reused = web_reusable(source->connection) && source->connection_port == target->port && !strcmp(source->connection_host, target->host);
  if(!reused) http_close(&source->connection);
  iorc status = io_failure;
  bool redirected = false;
  for(;;) {
   bool busy = false;
   webcurl_result result = reused ? web_transfer_restart(source->connection, &request, &check, connect_by, &busy)
                                  : web_transfer_open(&url, &request, false, (2UL * 1024UL * 1024UL), &check, connect_by, &busy, &source->connection);
   if(result != wc_ok) {
    status = busy ? io_busy : transfer_status(&check_context, result);
    http_close(&source->connection);
    if(reused && status == io_failure) {
     reused = false;
     continue;
    }
    return status;
   }
   memcpy(source->connection_host, target->host, target->host_length + 1U);
   source->connection_port = target->port;
   HttpReply *response = nullptr;
   bool headers = false;
   for(;;) {
    webcurl_bytes chunk;
    result = web_transfer_step(source->connection, &check, deadline, &chunk);
    if(result == wc_headers) {
     headers = true;
     const webcurl_http_head *head = web_transfer_head(source->connection);
     if(!head) break;
     if(http_redirect_status(head->status)) {
      webcurl_bytes location;
      outbound_url next;
      redirected =
      webcurl_http_find(head, "Location", &location) == 1 && resolve_redirect(target->value, target->value_length, (const char *)location.data, location.len, &next) && next.https;
      if(redirected) *target = next;
      break;
     }
     if(head->status != 200 || (head->has_length && head->content_length > limit)) break;
     bool encoding_ok = true;
     for(size_t i = 0; i < head->field_count; ++i) {
      const webcurl_field field = head->fields[i];
      if(http_field_is(field.name, "content-encoding") && !http_field_is(field.value, "identity")) encoding_ok = false;
     }
     if(!encoding_ok) break;
     const size_t body_limit = head->has_length ? (size_t)head->content_length : limit;
     response = reply_create(body_limit);
     if(!response) {
      status = io_oom;
      break;
     }
    } else if(result == wc_body) {
     if(!response) break;
     const http_reply_status appended = reply_append_sized(response, chunk.data, chunk.len, 0);
     if(appended != http_reply_ok) {
      status = appended == reply_nomem ? io_oom : io_failure;
      break;
     }
    } else if(result == wc_done) {
     if(response) {
      *out = response;
      response = nullptr;
      status = io_ok;
     }
     break;
    } else {
     status = transfer_status(&check_context, result);
     break;
    }
   }
   reply_free(response);
   if(status == io_ok && result == wc_done && web_reusable(source->connection)) web_transfer_finish(source->connection);
   else http_close(&source->connection);
   if(!headers && reused && status == io_failure) {
    reused = false;
    continue;
   }
   break;
  }
  if(!redirected) return status;
 }
 return io_no_source;
}
static bool duration_us(strview text, uint64_t *out) {
 uint64_t seconds = 0, fraction = 0;
 size_t pos = 0, digits = 0;
 while(pos < text.size && ascii_digit((unsigned char)text.data[pos])) {
  if(seconds > hlsdur_limit_us / UINT64_C(1'000'000)) return false;
  seconds = seconds * 10U + (unsigned)(text.data[pos++] - '0');
 }
 if(!pos) return false;
 if(pos < text.size && text.data[pos] == '.') {
  ++pos;
  while(pos < text.size && ascii_digit((unsigned char)text.data[pos])) {
   if(digits == 6) return false;
   fraction = fraction * 10U + (unsigned)(text.data[pos++] - '0');
   ++digits;
  }
  if(!digits) return false;
 }
 if(pos >= text.size || text.data[pos] != ',') return false;
 while(digits++ < 6) fraction *= 10;
 if(seconds > hlsdur_limit_us / UINT64_C(1'000'000) || ckd_mul(out, seconds, UINT64_C(1'000'000)) || ckd_add(out, *out, fraction)) return false;
 return *out > 0 && *out <= hlsdur_limit_us;
}
static iorc append_segment(hlssource *source, strview uri, uint64_t duration) {
 if(source->count >= 4096 || uri.size > url_max_bytes) return io_no_source;
 uint64_t end;
 if(ckd_add(&end, source->count ? source->end_us[source->count - 1U] : 0, duration) || end > hlsdur_limit_us) return io_no_source;
 if(source->count == source->capacity) {
  const size_t capacity = source->capacity ? source->capacity * 2U : 16;
  size_t bytes;
  if(ckd_mul(&bytes, capacity, sizeof(*source->segments))) return io_oom;
  strview *segments = realloc(source->segments, bytes);
  if(!segments) return io_oom;
  source->segments = segments;
  if(ckd_mul(&bytes, capacity, sizeof(*source->end_us))) return io_oom;
  uint64_t *ends = realloc(source->end_us, bytes);
  if(!ends) return io_oom;
  source->end_us = ends;
  source->capacity = capacity;
 }
 source->segments[source->count] = uri;
 source->end_us[source->count++] = end;
 return io_ok;
}
static iorc parse_manifest(hlssource *source) {
 const char *data = (const char *)source->manifest->data;
 const size_t size = source->manifest->size;
 uint64_t duration = 0;
 bool end = false, first = true;
 if(!data || !size || memchr(data, '\0', size)) return io_failure;
 for(size_t pos = 0; pos < size;) {
  const char *newline = memchr(data + pos, '\n', size - pos);
  size_t len = newline ? (size_t)(newline - (data + pos)) : size - pos;
  strview line = {data + pos, len};
  pos += len + (newline != nullptr);
  if(len && line.data[len - 1U] == '\r') --line.size;
  if(first) {
   first = false;
   if(!text_is(line, "#EXTM3U")) return io_no_source;
   continue;
  }
  if(!line.size) continue;
  if(end) return io_no_source;
  if(text_starts(line, "#EXT-X-MAP:URI=\"")) {
   const size_t prefix = sizeof("#EXT-X-MAP:URI=\"") - 1U;
   if(source->init.data || source->count || line.size <= prefix + 1U || line.data[line.size - 1U] != '"' || memchr(line.data + prefix, '"', line.size - prefix - 1U))
    return io_no_source;
   source->init = (strview){line.data + prefix, line.size - prefix - 1U};
  } else if(text_starts(line, "#EXTINF:")) {
   const size_t prefix = sizeof("#EXTINF:") - 1U;
   if(duration || !duration_us((strview){line.data + prefix, line.size - prefix}, &duration)) return io_no_source;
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
  iorc status = fetch(source, &source->base, (1024UL * 1024UL), false, &source->manifest);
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
 if(!resolve_redirect(source->base.value, source->base.value_length, uri.data, uri.size, &url) || !url.https) return io_no_source;
 return fetch(source, &url, (2UL * 1024UL * 1024UL), speculative, out);
}
static int prefetch_main(void *opaque) {
 hlssource *source = opaque;
 source->prefetch_status = fetch_segment(source, source->prefetch_index, true, &source->prefetched);
 atomic_store_explicit(&source->prefetch_done, true, memory_order_release);
 return 0;
}
static void join_prefetch(hlssource *source) {
 if(!source->prefetch_running) return;
 thrd_join(source->prefetch_thread, nullptr);
 source->prefetch_running = false;
}
static void drop_prefetch(hlssource *source) {
 if(!source->prefetch_pending) return;
 atomic_store_explicit(&source->prefetch_abort, true, memory_order_release);
 join_prefetch(source);
 reply_free(source->prefetched);
 source->prefetched = nullptr;
 source->prefetch_pending = false;
}
static void hls_prefetch(void *opaque, size_t index, bool retain_only) {
 hlssource *source = opaque;
 if(source->prefetch_pending && source->prefetch_index != index) drop_prefetch(source);
 if(retain_only || source->prefetch_pending || index >= source->count || hls_op_check(source) != io_ok) return;
 source->prefetch_index = index;
 source->prefetch_status = io_failure;
 atomic_store_explicit(&source->prefetch_abort, false, memory_order_release);
 atomic_store_explicit(&source->prefetch_done, false, memory_order_relaxed);
 if(thrd_create(&source->prefetch_thread, prefetch_main, source) != thrd_success) return;
 source->prefetch_running = true;
 source->prefetch_pending = true;
}
static iorc take_prefetch(hlssource *source) {
 atomic_store_explicit(&source->prefetch_awaited, true, memory_order_release);
 join_prefetch(source);
 atomic_store_explicit(&source->prefetch_awaited, false, memory_order_relaxed);
 const iorc status = source->prefetch_status;
 source->body = source->prefetched;
 source->prefetched = nullptr;
 source->prefetch_pending = false;
 return status;
}
static iorc hls_segment(void *opaque, size_t index, const uint8_t **data, size_t *size) {
 hlssource *source = opaque;
 *data = nullptr;
 *size = 0;
 if(!source->manifest || (index != SIZE_MAX && index >= source->count)) return io_bad_arg;
 if(source->prefetch_pending && source->prefetch_index != index) drop_prefetch(source);
 reply_free(source->body);
 source->body = nullptr;
 iorc status;
 if(source->prefetch_pending) {
  status = take_prefetch(source);
  if(status == io_busy || status == io_cancelled) {
   status = hls_op_check(source);
   if(status == io_ok) status = fetch_segment(source, index, false, &source->body);
  }
 } else {
  status = fetch_segment(source, index, false, &source->body);
 }
 if(status == io_ok) {
  *data = source->body->data;
  *size = source->body->size;
 }
 return status;
}
static iorc hls_begin(void *opaque, cancel_token *, uint64_t) {
 hlssource *source = opaque;
 if(source->prefetch_running && atomic_load_explicit(&source->prefetch_done, memory_order_acquire)) join_prefetch(source);
 return io_ok;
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
 atomic_init(&source->prefetch_abort, false);
 atomic_init(&source->prefetch_awaited, false);
 atomic_init(&source->prefetch_done, false);
 if(!out_parse_url(url, length, &source->base) || !source->base.https) {
  free(source);
  return io_no_source;
 }
 const in_ops ops = {.begin_operation = hls_begin, .destroy = hls_free, .segments = hls_segments, .segment = hls_segment, .prefetch_segment = hls_prefetch};
 iorc status = input_create(source, &ops, out);
 if(status == io_ok) source->input = *out;
 else hls_free(source);
 return status;
}
