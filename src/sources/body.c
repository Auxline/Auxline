// SPDX-License-Identifier: Apache-2.0
#define ZLIB_CONST
#include "body.h"
#include "fetch.h"
#include "grow.h"
#include <limits.h>
#include <stdlib.h>
#include <zlib.h>
#include <string.h>
typedef struct html_capture {
 size_t opening, closing, start;
 char *data;
 size_t used, capacity;
 bool found, done;
} html_capture;
typedef struct html_reader {
 const htmlpart *parts;
 html_capture captures[2];
 size_t count, offset;
} html_reader;
static size_t find_marker(const uint8_t *bytes, size_t size, const char *marker, size_t length, size_t *matched) {
 size_t i = 0;
 while(i < size) {
  if(!*matched) {
   const uint8_t *next = memchr(bytes + i, marker[0], size - i);
   if(!next) break;
   i = (size_t)(next - bytes);
  }
  const uint8_t byte = bytes[i++];
  while(*matched && byte != (uint8_t)marker[*matched]) {
   size_t overlap = *matched - 1U;
   while(overlap && memcmp(marker, marker + *matched - overlap, overlap)) --overlap;
   *matched = overlap;
  }
  if(byte == (uint8_t)marker[*matched] && ++*matched == length) return i;
 }
 return 0;
}
static webcurl_result capture_bytes(html_capture *capture, const void *data, size_t size) {
 const size_t total = capture->used + size;
 if(total > capture->capacity) {
  size_t capacity = capture->capacity ? capture->capacity : 256;
  char *buffer = grow_array(capture->data, &capacity, total, 256, SIZE_MAX, 1);
  if(!buffer) return wc_nomem;
  capture->data = buffer;
  capture->capacity = capacity;
 }
 if(size) memcpy(capture->data + capture->used, data, size);
 capture->used = total;
 return wc_ok;
}
static webcurl_result append_bytes(httpreply *response, const void *data, size_t size) { return reply_add(response, data, size, 0) == http_reply_ok ? wc_ok : wc_nomem; }
static webcurl_result save_part(html_reader *reader, httpreply *response, html_capture *capture, const void *data, size_t size) {
 return reader->count == 1 ? append_bytes(response, data, size) : capture_bytes(capture, data, size);
}
static webcurl_result html_read(html_reader *reader, httpreply *response, webcurl_bytes chunk) {
 const size_t offset = reader->offset + chunk.len;
 bool done = true;
 for(size_t i = 0; i < reader->count; ++i) {
  html_capture *capture = &reader->captures[i];
  if(capture->done) continue;
  const htmlpart *part = &reader->parts[i];
  size_t from = 0;
  if(!capture->found) {
   const size_t length = strlen(part->open);
   from = find_marker(chunk.data, chunk.len, part->open, length, &capture->opening);
   if(!from) {
    done = false;
    continue;
   }
   capture->found = true;
   capture->start = reader->offset + from - length;
   webcurl_result result = save_part(reader, response, capture, part->open, length);
   if(result != wc_ok) return result;
  }
  const size_t end = find_marker(chunk.data + from, chunk.len - from, part->close, strlen(part->close), &capture->closing);
  webcurl_result result = save_part(reader, response, capture, chunk.data + from, end ? end : chunk.len - from);
  if(result != wc_ok) return result;
  capture->done = end != 0;
  done = done && capture->done;
 }
 reader->offset = offset;
 return done ? wc_done : wc_ok;
}
static webcurl_result html_finish(html_reader *reader, httpreply *response) {
 if(reader->count < 2) return wc_ok;
 const size_t first = reader->captures[0].start > reader->captures[1].start ? 1 : 0;
 for(size_t i = 0; i < reader->count; ++i) {
  const html_capture *capture = &reader->captures[first ^ i];
  if(!capture->done) continue;
  webcurl_result status = append_bytes(response, capture->data, capture->used);
  if(status != wc_ok) return status;
 }
 return wc_ok;
}
static void html_clear(html_reader *reader) {
 for(size_t i = 0; i < reader->count; ++i) free(reader->captures[i].data);
}
typedef struct gzip_state {
 z_stream stream;
 bool ended;
 uint8_t buffer[16U * 1024U];
} gzip_state;
static gzip_state *gzip_open(void) {
 gzip_state *gzip = calloc(1, sizeof(*gzip));
 if(!gzip) return nullptr;
 if(inflateInit2(&gzip->stream, 15 + 16) != Z_OK) {
  free(gzip);
  return nullptr;
 }
 return gzip;
}
static webcurl_result provider_body(httpreply *response, html_reader *reader, const fetch_request *request, size_t *check_after, webcurl_bytes body) {
 if(reader) return html_read(reader, response, body);
 const webcurl_result result = append_bytes(response, body.data, body.len);
 if(result != wc_ok || !request->body_enough) return result;
 const strview prefix = reply_text(response);
 if(prefix.size < *check_after) return result;
 if(request->body_enough(request->body_context, prefix)) return wc_done;
 *check_after = prefix.size * 2U;
 return result;
}
static webcurl_result inflate_body(const fetch_request *request, httpreply *response, html_reader *reader, gzip_state *gzip, size_t *check_after, webcurl_bytes input,
                                   int64_t deadline) {
 for(;;) {
  const webcurl_result checked = webdeadline(&(const media_web_check){provider_op_check, request}, deadline);
  if(checked != wc_ok) return checked;
  z_stream *stream = &gzip->stream;
  if(gzip->ended) {
   if(!input.len) return wc_ok;
   if(inflateReset(stream) != Z_OK) return wc_invalid;
   gzip->ended = false;
  }
  const uInt available = input.len > UINT_MAX ? UINT_MAX : (uInt)input.len;
  const uInt output = sizeof(gzip->buffer);
  stream->next_in = (const Bytef *)input.data;
  stream->avail_in = available;
  stream->next_out = gzip->buffer;
  stream->avail_out = output;
  const int code = inflate(stream, Z_NO_FLUSH);
  const size_t used = available - stream->avail_in, written = output - stream->avail_out;
  if(code != Z_OK && code != Z_BUF_ERROR && code != Z_STREAM_END) return code == Z_MEM_ERROR ? wc_nomem : wc_invalid;
  if(code == Z_STREAM_END) gzip->ended = true;
  if(written) {
   const webcurl_result appended = provider_body(response, reader, request, check_after, (webcurl_bytes){gzip->buffer, written});
   if(appended != wc_ok) return appended;
  }
  if(!used && !written) return input.len ? wc_invalid : wc_ok;
  if(used) {
   input.data += used;
   input.len -= used;
  }
  if(!input.len && written < sizeof(gzip->buffer)) return wc_ok;
 }
}
static void copy_header(const webcurl_http_head *head, const char *name, char *out, size_t capacity) {
 webcurl_bytes value;
 if(webcurl_http_find(head, name, &value) == 1 && value.len < capacity) text_copyz(out, (strview){(const char *)value.data, value.len});
}
webcurl_result fetch_receive(const fetch_request *request, web_transfer *transfer, httpreply *response, int64_t deadline, long *http_status, bool *fully_read) {
 const media_web_check check = {provider_op_check, request};
 webcurl_result result = wc_ok;
 gzip_state *gzip = nullptr;
 html_reader html = {.parts = request->html_parts, .count = request->html_part_count};
 html_reader *reader = nullptr;
 size_t check_after = 8U * 1024U;
 while(result == wc_ok) {
  webcurl_bytes chunk;
  result = xferstep(transfer, &check, deadline, &chunk);
  if(result == wc_headers) {
   const webcurl_http_head *head = xferhead(transfer);
   if(head->status < 200) {
    result = wc_invalid;
    break;
   }
   *http_status = (long)head->status;
   if(head->status != 200) check_after = SIZE_MAX;
   if(head->status == 200 && html.count) reader = &html;
   if(request->redirurl && head->status >= 300 && head->status < 400) copy_header(head, "Location", request->redirurl, request->redirmax);
   if(request->retry_after && (head->status == 429 || head->status == 503)) {
    memcpy(request->retry_after, "60", sizeof("60"));
    copy_header(head, "Retry-After", request->retry_after, request->retryslot);
   }
   webcurl_bytes encoding = {};
   const size_t encodings = webcurl_http_find(head, "Content-Encoding", &encoding);
   const bool compressed = encodings == 1 && field_equals(encoding, "gzip");
   if(encodings > 1 || (encodings == 1 && !compressed && !field_equals(encoding, "identity"))) {
    result = wc_invalid;
    break;
   }
   if(compressed) {
    gzip = gzip_open();
    if(!gzip) {
     result = wc_nomem;
     break;
    }
   }
   result = wc_ok;
  } else if(result == wc_body) {
   result = gzip ? inflate_body(request, response, reader, gzip, &check_after, chunk, deadline) : provider_body(response, reader, request, &check_after, chunk);
   if(result == wc_done) {
    result = wc_ok;
    break;
   }
  } else if(result == wc_done) {
   if(gzip) {
    result = inflate_body(request, response, reader, gzip, &check_after, (webcurl_bytes){}, deadline);
    if(result == wc_ok || result == wc_done) result = gzip->ended ? wc_ok : wc_invalid;
   } else result = wc_ok;
   *fully_read = result == wc_ok;
   break;
  } else {
   break;
  }
 }
 if(result == wc_ok && reader) result = html_finish(reader, response);
 html_clear(&html);
 if(gzip) {
  inflateEnd(&gzip->stream);
  free(gzip);
 }
 return result;
}
