// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "grow.h"
#include "lyrics-format.h"
#include "../protocol/response-writer.h"
static bool timestamp(const char **cursor, const char *end, int64_t *time) {
 const char *p = *cursor;
 if(p == end || *p++ != '[') return false;
 int64_t minutes = 0;
 if(p == end || !ascii_digit((unsigned char)*p)) return false;
 while(p < end && ascii_digit((unsigned char)*p)) {
  minutes = minutes * 10 + (*p++ - '0');
  if(minutes > 60) return false;
 }
 if(end - p < 4 || *p++ != ':' || !ascii_digit((unsigned char)p[0]) || !ascii_digit((unsigned char)p[1])) return false;
 const int seconds = (p[0] - '0') * 10 + p[1] - '0';
 p += 2;
 if(seconds >= 60) return false;
 int64_t fraction = 0;
 if(p < end && *p == '.') {
  ++p;
  int scale = 100;
  if(p == end || !ascii_digit((unsigned char)*p)) return false;
  while(p < end && ascii_digit((unsigned char)*p)) {
   fraction += (*p++ - '0') * scale;
   scale /= 10;
  }
 }
 if(p == end || *p++ != ']') return false;
 *time = minutes * 60000 + seconds * 1000 + fraction;
 *cursor = p;
 return true;
}
static int compare_lines(const void *a, const void *b) {
 const lyricsline *left = a, *right = b;
 if(left->time != right->time) return (left->time > right->time) - (left->time < right->time);
 return (left->text.data > right->text.data) - (left->text.data < right->text.data);
}
static bool parse_lines(lyrics_data *data, yyjson_val *value, int64_t duration) {
 const char *text = yyjson_get_str(value);
 if(!text) return true;
 const char *end = text + yyjson_get_len(value);
 size_t capacity = 0;
 size_t bytes = 0;
 while(text < end) {
  const char *line_end = memchr(text, '\n', (size_t)(end - text));
  if(!line_end) line_end = end;
  const char *content_end = line_end;
  if(content_end > text && content_end[-1] == '\r') --content_end;
  const char *content = text;
  const size_t first = data->count;
  for(int64_t time; timestamp(&content, content_end, &time);) {
   if(data->count == 4096) return false;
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
  text = line_end == end ? end : line_end + 1;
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
