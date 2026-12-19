// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "html-parts.h"
#include <stdlib.h>
#include <string.h>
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
webcurl_result append_bytes(HttpReply *response, const void *data, size_t size) { return reply_append_sized(response, data, size, 0) == http_reply_ok ? wc_ok : wc_nomem; }
static webcurl_result save_part(html_reader *reader, HttpReply *response, html_capture *capture, const void *data, size_t size) {
 return reader->count == 1 ? append_bytes(response, data, size) : capture_bytes(capture, data, size);
}
webcurl_result html_read(html_reader *reader, HttpReply *response, webcurl_bytes chunk) {
 const size_t offset = reader->offset + chunk.len;
 bool done = true;
 for(size_t i = 0; i < reader->count; ++i) {
  html_capture *capture = &reader->captures[i];
  if(capture->done) continue;
  const sources_html_part *part = &reader->parts[i];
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
webcurl_result html_finish(html_reader *reader, HttpReply *response) {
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
void html_clear(html_reader *reader) {
 for(size_t i = 0; i < reader->count; ++i) free(reader->captures[i].data);
}
