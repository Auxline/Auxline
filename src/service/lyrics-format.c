// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "grow.h"
#include "lyrics-format.h"
#include "../protocol/response-writer.h"
static bool timestamp(const char **cursor, const char *end, int64_t *time) {
 strview line = {*cursor, (size_t)(end - *cursor)};
 if(!text_take(&line, "[")) return false;
 strview section = text_split(&line, ']');
 if(!line.data) return false;
 const strview minutes = text_split(&section, ':');
 const strview seconds = text_split(&section, '.');
 uint64_t m, s;
 if(seconds.size != 2 || !ascii_uint(minutes.data, minutes.size, 10, 60, &m) || !ascii_uint(seconds.data, seconds.size, 10, 59, &s)) return false;
 int64_t fraction = 0;
 int scale = 100;
 if(section.data && !section.size) return false;
 for(size_t i = 0; i < section.size; ++i, scale /= 10) {
  const unsigned char digit = (unsigned char)section.data[i];
  if(!ascii_digit(digit)) return false;
  fraction += (digit - '0') * scale;
 }
 *time = (int64_t)(m * 60000 + s * 1000) + fraction;
 *cursor = line.data;
 return true;
}
static int compare_lines(const void *a, const void *b) {
 const lyricsline *left = a, *right = b;
 if(left->time != right->time) return (left->time > right->time) - (left->time < right->time);
 return (left->text.data > right->text.data) - (left->text.data < right->text.data);
}
static bool parse_lines(lyrics_data *data, yyjson_val *value, int64_t duration) {
 strview rest = {yyjson_get_str(value), yyjson_get_len(value)};
 if(!rest.data) return true;
 size_t capacity = 0, bytes = 0;
 while(rest.size) {
  const strview line = text_split(&rest, '\n');
  const char *content = line.data, *content_end = content + line.size;
  if(line.size && content_end[-1] == '\r') --content_end;
  const size_t first = data->count;
  for(int64_t time; timestamp(&content, content_end, &time);) {
   if(data->count == capacity) {
    lyricsline *lines = grow_array(data->lines, &capacity, data->count + 1U, 32, 4096, sizeof(*lines));
    if(!lines) return false;
    data->lines = lines;
   }
   data->lines[data->count++] = (lyricsline){.time = time};
  }
  for(size_t i = first; i < data->count; ++i) {
   data->lines[i].text = (strview){content, (size_t)(content_end - content)};
   bytes += data->lines[i].text.size;
   if(bytes > 512U * 1024U) return false;
  }
 }
 if(data->count > 1) qsort(data->lines, data->count, sizeof(*data->lines), compare_lines);
 while(data->count && data->lines[data->count - 1U].time > duration) --data->count;
 return true;
}
static void lines_free(lyrics_data *data) {
 free(data->lines);
 data->lines = nullptr;
 data->count = 0;
}
void lyrics_data_free(lyrics_data *data) {
 json_reply_free(&data->body);
 lines_free(data);
}
unsigned int lyrics_format(yyjson_val *root, int64_t duration, lyrics_data *data, bool index) {
 jsonreply *out = &data->body;
 if(yyjson_get_bool(yyjson_obj_get(root, "instrumental"))) return 204;
 yyjson_val *plain = yyjson_obj_get(root, "plainLyrics");
 yyjson_val *synced = yyjson_obj_get(root, "syncedLyrics");
 if(!parse_lines(data, synced, duration)) {
  lines_free(data);
  return 502;
 }
 if(!data->count && (!yyjson_is_str(plain) || !yyjson_get_len(plain))) {
  lines_free(data);
  return 204;
 }
 bool ok = lit(out, "{\"sourceName\":\"lrclib\",\"provider\":\"lrclib\",\"text\":") &&
           (yyjson_is_str(plain) ? string(out, (strview){yyjson_get_str(plain), yyjson_get_len(plain)}) : lit(out, "null")) && lit(out, ",\"lines\":[");
 for(size_t i = 0; ok && i < data->count; ++i) {
  lyricsline *line = &data->lines[i];
  const int64_t end = i + 1U < data->count ? data->lines[i + 1U].time : duration;
  ok = i == 0 || byte(out, ',');
  const size_t offset = out->size;
  ok = ok && lit(out, "{\"timestamp\":") && signed_number(out, line->time) && lit(out, ",\"duration\":") && signed_number(out, end - line->time) && lit(out, ",\"line\":") &&
       string(out, line->text) && lit(out, ",\"plugin\":{}}");
  if(index) line->json = (typeof(line->json)){offset, out->size - offset};
 }
 ok = ok && lit(out, "],\"plugin\":{}}");
 if(!ok || !index || !data->count) lines_free(data);
 return ok ? 200 : 502;
}
