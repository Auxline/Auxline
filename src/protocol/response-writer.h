// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "grow.h"
#include "utf8.h"
#include "responses.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>
bool append_filters(jsonreply *buffer, const plr *player);
bool json_append_track(jsonreply *buffer, const trackref *track, strview encoded, int64_t position, bool options, strview user_data);
bool json_text_list(jsonreply *buffer, const strview *values, size_t count);
bool json_info_features(jsonreply *buffer, const infoview *info);
static constexpr size_t max_reply_bytes = 128U * 1024U * 1024U;
#define lit(b, s) append((b), (s), sizeof(s) - 1u)
[[maybe_unused]] static bool reserve(jsonreply *buffer, size_t extra) {
 if(buffer->size > max_reply_bytes || extra > max_reply_bytes - buffer->size) return false;
 const size_t required = buffer->size + extra + 1U;
 if(required <= buffer->capacity) return true;
 const size_t capacity = grow_count(buffer->capacity, required, 256, max_reply_bytes + 1U);
 char *next = realloc(buffer->data, capacity);
 if(!next) return false;
 next[buffer->size] = '\0';
 buffer->data = next;
 buffer->capacity = capacity;
 return true;
}
[[maybe_unused]] static bool append(jsonreply *buffer, const char *data, size_t size) {
 if(!reserve(buffer, size)) return false;
 if(size) memcpy(buffer->data + buffer->size, data, size);
 buffer->size += size;
 buffer->data[buffer->size] = '\0';
 return true;
}
[[maybe_unused]] static bool byte(jsonreply *buffer, char value) { return append(buffer, &value, 1); }
[[maybe_unused]] static bool finish(jsonreply *out, jsonreply *buffer, bool success) {
 if(!success) {
  json_reply_free(buffer);
  return false;
 }
 *out = *buffer;
 *buffer = (jsonreply){};
 return true;
}
[[maybe_unused]] static bool string(jsonreply *buffer, strview value) {
 static const char hex[] = "0123456789abcdef";
 if(value.size > max_reply_bytes || !byte(buffer, '"')) return false;
 size_t i = 0, begin = 0;
 while(i < value.size) {
  unsigned char c = (unsigned char)value.data[i];
  if(c >= 0x20 && c < 0x80 && c != '"' && c != '\\') {
   ++i;
   continue;
  }
  const char *escaped = nullptr;
  switch(c) {
  case '"': escaped = "\\\""; break;
  case '\\': escaped = "\\\\"; break;
  case '\b': escaped = "\\b"; break;
  case '\f': escaped = "\\f"; break;
  case '\n': escaped = "\\n"; break;
  case '\r': escaped = "\\r"; break;
  case '\t': escaped = "\\t"; break;
  }
  if(c >= 0x80) {
   const size_t count = utf8_size((const unsigned char *)value.data + i, value.size - i);
   if(count) {
    i += count;
    continue;
   }
  }
  if(i != begin && !append(buffer, value.data + begin, i - begin)) return false;
  if(escaped) {
   if(!append(buffer, escaped, 2)) return false;
  } else if(c < 0x20) {
   char seq[6] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 15u]};
   if(!append(buffer, seq, sizeof(seq))) return false;
  } else if(!lit(buffer, "\xef\xbf\xbd")) {
   return false;
  }
  begin = ++i;
 }
 return (i == begin || append(buffer, value.data + begin, i - begin)) && byte(buffer, '"');
}
[[maybe_unused]] static bool boolean(jsonreply *buffer, bool value) { return value ? lit(buffer, "true") : lit(buffer, "false"); }
static inline bool write_number(jsonreply *buffer, yyjson_val *number) {
 char text[40];
 const char *end = yyjson_write_number(number, text);
 return end && append(buffer, text, (size_t)(end - text));
}
[[maybe_unused]] static bool signed_number(jsonreply *buffer, int64_t value) {
 yyjson_val number = {};
 return yyjson_set_sint(&number, value) && write_number(buffer, &number);
}
[[maybe_unused]] static bool unsigned_number(jsonreply *buffer, uint64_t value) {
 yyjson_val number = {};
 return yyjson_set_uint(&number, value) && write_number(buffer, &number);
}
[[maybe_unused]] static bool real_number(jsonreply *buffer, double value) {
 if(!isfinite(value)) return lit(buffer, "null");
 yyjson_val number = {};
 return yyjson_set_real(&number, value) && write_number(buffer, &number);
}
[[maybe_unused]] static bool append_state(jsonreply *buffer, voicestatus status, int64_t position, int64_t time) {
 return lit(buffer, "{\"connected\":") && boolean(buffer, status.connected) && lit(buffer, ",\"ready\":") && boolean(buffer, status.ready) && lit(buffer, ",\"encrypting\":") &&
        boolean(buffer, status.awaiting_dave) && lit(buffer, ",\"ping\":") && signed_number(buffer, status.ping_ms) && lit(buffer, ",\"position\":") &&
        signed_number(buffer, position) && lit(buffer, ",\"time\":") && signed_number(buffer, time) && byte(buffer, '}');
}
