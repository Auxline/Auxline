// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "http-reply.h"
#include "http-fetch.h"
#include "redirect.h"
#include <stdlib.h>
#include <string.h>
static bool http_parse_range(const char *value, size_t length, httprange *output) {
 strview range = {value, length};
 if(!text_take_ci(&range, "bytes ")) return false;
 strview total = range;
 strview partial = text_split(&total, '/');
 strview first = text_split(&partial, '-');
 return total.data && partial.data && ascii_uint(first.data, first.size, 10, UINT64_MAX, &output->first) && ascii_uint(partial.data, partial.size, 10, UINT64_MAX, &output->last) &&
        ascii_uint(total.data, total.size, 10, UINT64_MAX, &output->total) && output->first <= output->last && output->last < output->total;
}
iorc media_read_head(httpresp *response, const webcurl_http_head *head) {
 response->status = (long)head->status;
 if(response->initial && head->status == 200) {
  response->body_limit = SIZE_MAX;
  if(head->has_length) response->content_length = head->content_length;
 }
 const bool redirect = http_redirect_status(response->status);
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
iorc media_write_body(httpresp *response, webcurl_bytes body) {
 if(http_redirect_status(response->status)) return io_ok;
 const size_t hint = response->status == 206 ? (size_t)response->content_length : 0;
 const http_reply_status body_status = reply_append_sized(response->body, body.data, body.len, hint);
 if(body_status == reply_body_limit) return io_no_source;
 return body_status == reply_nomem ? io_oom : io_ok;
}
