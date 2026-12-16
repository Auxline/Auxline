// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "http-reply.h"
#include "http-fetch.h"
#include "redirect.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
static bool starts_with_ci(const char *value, size_t length, const char *prefix, size_t prefix_length) {
 return value != nullptr && prefix && length >= prefix_length && ascii_eq(value, prefix, prefix_length);
}
static bool http_parse_range(const char *value, size_t length, httprange *output) {
 strview range = {value, length};
 while(range.size && (*range.data == ' ' || *range.data == '\t')) {
  ++range.data;
  --range.size;
 }
 while(range.size) {
  const char last = range.data[range.size - 1];
  if(last != '\r' && last != '\n' && last != ' ' && last != '\t') break;
  --range.size;
 }
 if(!text_take_ci(&range, "bytes ")) return false;
 strview total = range;
 strview partial = text_split(&total, '/');
 strview first = text_split(&partial, '-');
 return total.data && partial.data && ascii_uint(first.data, first.size, 10, UINT64_MAX, &output->first) && ascii_uint(partial.data, partial.size, 10, UINT64_MAX, &output->last) &&
        ascii_uint(total.data, total.size, 10, UINT64_MAX, &output->total) && output->first <= output->last && output->last < output->total;
}
void clear_location(httpresp *response) {
 free(response->location);
 response->location = nullptr;
 response->location_len = 0;
}
void media_release_body(httpresp *response) {
 reply_free(response->body);
 response->body = nullptr;
 response->progress = 0;
}
void http_media_reset(httpresp *response, size_t range_limit, bool initial, size_t redirect_drop_limit) {
 reply_free(response->body);
 clear_location(response);
 *response = (httpresp){
 .body = reply_create(initial ? 8U * 1024U * 1024U : range_limit),
 .body_limit = range_limit,
 .redirect_drop_limit = redirect_drop_limit,
 .initial = initial,
 };
}
bool media_read_head(httpresp *response, const webcurl_http_head *head) {
 if(!head || head->status < 200 || head->status > 599) return false;
 response->status = (long)head->status;
 if(response->initial && head->status == 200) {
  response->body_limit = 8U * 1024U * 1024U;
  response->length_seen = head->has_length;
  response->content_length = head->content_length;
 }
 bool live = head->icy, mp3 = false, location = false, encoding = false;
 for(size_t index = 0; index < head->field_count; ++index) {
  const webcurl_field field = head->fields[index];
  if(!http_field_fits(field)) return false;
  const char *value = (const char *)field.value.data;
  const size_t length = field.value.len;
  if(http_field_is(field.name, "Location")) {
   if(location || !http_header_text(value, length)) return false;
   if(http_redirect_status(response->status)) {
    response->location = malloc(length);
    if(!response->location) return false;
    memcpy(response->location, value, length);
    response->location_len = length;
   }
   location = true;
  } else if(http_redirect_status(response->status)) {
   continue;
  } else if(response->initial && (head->status == 200 || head->status == 206) && starts_with_ci((const char *)field.name.data, field.name.len, "icy-", 4)) {
   live = true;
  } else if(response->initial && head->status == 200 && http_field_is(field.name, "Content-Type")) {
   mp3 = starts_with_ci(value, length, "audio/mpeg", 10) || starts_with_ci(value, length, "audio/mp3", 9);
  } else if(http_field_is(field.name, "Content-Range")) {
   if(response->range_seen || !http_parse_range(value, length, &response->range)) return false;
   response->range_seen = true;
  } else if(http_field_is(field.name, "Content-Encoding")) {
   if(encoding || !http_field_is(field.value, "identity")) return false;
   encoding = true;
  }
 }
 if(head->status == 206 && !head->chunked && head->has_length && head->content_length <= response->body_limit && response->range_seen &&
    head->content_length == response->range.last - response->range.first + 1U) {
  response->length_seen = true;
  response->content_length = head->content_length;
 }
 response->headers_done = true;
 if(response->initial && (head->status == 200 || head->status == 206) && (live || (head->status == 200 && !head->has_length && mp3))) response->body_exceeded = true;
 if(response->initial && head->status == 200 && head->has_length && head->content_length > 8U * 1024U * 1024U) response->body_exceeded = true;
 return true;
}
iorc media_write_body(httpresp *response, webcurl_bytes body) {
 if(http_redirect_status(response->status)) {
  size_t total;
  if(ckd_add(&total, response->redirect_discarded, body.len) || total > response->redirect_drop_limit) return io_no_source;
  response->redirect_discarded = total;
  return io_ok;
 }
 size_t total;
 if(ckd_add(&total, response->body->size, body.len) || total > response->body_limit) return io_no_source;
 const size_t hint = response->status == 206 && response->length_seen ? (size_t)response->content_length : 0;
 const http_reply_status body_status = reply_append_sized(response->body, body.data, body.len, hint);
 if(body_status == reply_body_limit) return io_no_source;
 if(body_status == reply_nomem) return io_oom;
 if(body_status != http_reply_ok) return io_failure;
 return io_ok;
}
