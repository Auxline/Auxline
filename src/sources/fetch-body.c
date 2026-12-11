// SPDX-License-Identifier: Apache-2.0
#include "fetch-body.h"
#include "html-parts.h"
#include <limits.h>
#include <stdlib.h>
#include <zlib.h>
typedef struct gzip_state {
 z_stream stream;
 size_t left;
 bool ended;
 uint8_t buffer[16U * 1024U];
} gzip_state;
static gzip_state *gzip_open(size_t limit) {
 gzip_state *gzip = calloc(1, sizeof(*gzip));
 if(!gzip) return nullptr;
 if(inflateInit2(&gzip->stream, 15 + 16) != Z_OK) {
  free(gzip);
  return nullptr;
 }
 gzip->left = limit;
 return gzip;
}
static webcurl_result provider_body(HttpReply *response, html_reader *reader, const fetch_request *request, size_t *check_after, webcurl_bytes body) {
 if(reader) return html_read(reader, response, body);
 const webcurl_result result = append_bytes(response, body.data, body.len);
 if(result != wc_ok || !request->body_enough) return result;
 const strview prefix = reply_text(response);
 if(prefix.size < *check_after) return result;
 if(request->body_enough(request->body_context, prefix)) return wc_done;
 *check_after = prefix.size * 2U;
 return result;
}
static webcurl_result inflate_body(const fetch_request *request, HttpReply *response, html_reader *reader, gzip_state *gzip, size_t *check_after, webcurl_bytes input,
                                   int64_t deadline) {
 for(;;) {
  const webcurl_result checked = web_check_deadline(&(const media_web_check){provider_op_check, (void *)request}, deadline);
  if(checked != wc_ok) return checked;
  z_stream *stream = &gzip->stream;
  if(gzip->ended) {
   if(!input.len) return wc_ok;
   if(inflateReset(stream) != Z_OK) return wc_invalid;
   gzip->ended = false;
  }
  const uInt available = input.len > UINT_MAX ? UINT_MAX : (uInt)input.len;
  const size_t room = gzip->left < sizeof(gzip->buffer) ? gzip->left : sizeof(gzip->buffer);
  const uInt output = room ? (uInt)room : 1;
  stream->next_in = (z_const Bytef *)input.data;
  stream->avail_in = available;
  stream->next_out = gzip->buffer;
  stream->avail_out = output;
  const int code = inflate(stream, Z_NO_FLUSH);
  const size_t used = available - stream->avail_in, written = output - stream->avail_out;
  stream->next_in = nullptr;
  stream->next_out = nullptr;
  stream->avail_in = stream->avail_out = 0;
  if(!room && written) return wc_limit;
  if(code != Z_OK && code != Z_BUF_ERROR && code != Z_STREAM_END) return code == Z_MEM_ERROR ? wc_nomem : wc_invalid;
  if(code == Z_STREAM_END) gzip->ended = true;
  if(written) {
   gzip->left -= written;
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
webcurl_result fetch_receive(const fetch_request *request, web_transfer *transfer, HttpReply *response, size_t limit, int64_t deadline, long *http_status, bool *fully_read) {
 const media_web_check check = {provider_op_check, (void *)request};
 webcurl_result result = wc_ok;
 gzip_state *gzip = nullptr;
 html_reader html = {.parts = request->html_parts, .count = request->html_part_count, .limit = limit};
 html_reader *reader = nullptr;
 size_t check_after = 8U * 1024U;
 while(result == wc_ok) {
  webcurl_bytes chunk;
  result = web_transfer_step(transfer, &check, deadline, &chunk);
  if(result == wc_headers) {
   const webcurl_http_head *head = web_transfer_head(transfer);
   if(!head || head->status < 200) {
    result = wc_invalid;
    break;
   }
   *http_status = (long)head->status;
   if(head->status != 200) check_after = SIZE_MAX;
   if(head->status == 200 && html.count) reader = &html;
   if(request->redirect_location && head->status >= 300 && head->status < 400) {
    webcurl_bytes location;
    if(webcurl_http_find(head, "Location", &location) == 1 && location.len < request->redirect_capacity) {
     memcpy(request->redirect_location, location.data, location.len);
     request->redirect_location[location.len] = 0;
    }
   }
   if(request->retry_after && (head->status == 429 || head->status == 503)) {
    if(request->retry_after_capacity >= sizeof("60")) memcpy(request->retry_after, "60", sizeof("60"));
    webcurl_bytes retry_after;
    if(webcurl_http_find(head, "Retry-After", &retry_after) == 1 && retry_after.len < request->retry_after_capacity) {
     memcpy(request->retry_after, retry_after.data, retry_after.len);
     request->retry_after[retry_after.len] = 0;
    }
   }
   webcurl_bytes encoding = {};
   const size_t encodings = webcurl_http_find(head, "Content-Encoding", &encoding);
   if(encodings > 1 || (encodings == 1 && !field_equals(encoding, "gzip") && !field_equals(encoding, "identity"))) {
    result = wc_invalid;
    break;
   }
   if(encodings && field_equals(encoding, "gzip")) {
    gzip = gzip_open(limit);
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
    if(result == wc_ok || result == wc_done) result = gzip->ended ? wc_done : wc_invalid;
   }
   if(result == wc_done) result = wc_ok;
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
