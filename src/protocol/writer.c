// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "encoded.h"
#include "writer.h"
#include <stdarg.h>
#include <stdio.h>
static void room(json *b, size_t more) {
 if(b->cap - b->size < more) b->data = growarray(b->data, &b->cap, b->size + more, 256, 1);
}
void raw(json *b, strview text) {
 room(b, text.size + 1);
 textcopyz(b->data + b->size, text);
 b->size += text.size;
}
void add(json *b, const char *format, ...) {
 for(size_t n = 64;;) {
  room(b, n + 1);
  va_list args;
  va_start(args, format);
  n = (size_t)vsnprintf(b->data + b->size, b->cap - b->size, format, args);
  va_end(args);
  if(n >= b->cap - b->size) continue;
  b->size += n;
  return;
 }
}
void quote(json *b, strview text) {
 room(b, text.size * 6 + 3);
 char *p = b->data + b->size;
 *p++ = '"';
 for(size_t i = 0; i < text.size; ++i) {
  const char c = text.data[i];
  if((unsigned char)c < 32) {
   p += sprintf(p, "\\u%04x", (unsigned)c);
   continue;
  }
  if(c == '"' || c == '\\') *p++ = '\\';
  *p++ = c;
 }
 *p++ = '"';
 b->size = (size_t)(p - b->data);
}
void pair(json *b, const char *key, strview value) {
 add(b, ",\"%s\":", key);
 quote(b, value);
}
static void field(json *b, const char *key, strview value) {
 add(b, ",\"%s\":", key);
 if(value.size) quote(b, value);
 else add(b, "null");
}
void writetrack(json *b, const trackref *t, strview encoded, bool options, strview userdata) {
 add(b, "{\"encoded\":");
 if(encoded.size) quote(b, encoded);
 else trackencode(t, b);
 add(b, ",\"info\":{\"identifier\":");
 quote(b, t->identifier);
 add(b, ",\"isSeekable\":%s,\"author\":", yes(t->seekable));
 quote(b, t->author);
 add(b, ",\"length\":%" PRId64 ",\"isStream\":false,\"position\":%" PRId64 ",\"title\":", t->length_ms, t->position_ms);
 quote(b, t->title);
 field(b, "uri", t->uri);
 field(b, "artworkUrl", t->artworkurl);
 field(b, "isrc", t->isrc);
 pair(b, "sourceName", t->sourcename);
 add(b, "},\"pluginInfo\":{");
 for(size_t i = 0; options && i < t->trackcount; ++i) {
  const trackopt *item = &t->audiotracks[i];
  add(b, i ? ",{\"id\":" : "\"audioTracks\":[{\"id\":");
  quote(b, item->id);
  pair(b, "name", item->name);
  add(b, ",\"isDefault\":%s,\"isAutoDubbed\":%s", yes(item->main), yes(item->dubbed));
  add(b, i + 1 < t->trackcount ? "}" : "}]");
 }
 add(b, "},\"userData\":");
 raw(b, userdata.size ? userdata : textfrom("{}"));
 add(b, "}");
}
