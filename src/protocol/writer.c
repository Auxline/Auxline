// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "writer.h"
#include "crypto.h"
#include "json.h"
#include <stdarg.h>
#include <stddefer.h>
#include <stdio.h>
static void room(json *b, size_t more) {
 if(b->cap - b->size < more) b->data= growarray(b->data, &b->cap, b->size + more, 256, 1);
}
void raw(json *b, strview text) {
 room(b, text.size + 1);
 textcopyz(b->data + b->size, text);
 b->size+= text.size;
}
void add(json *b, const char *format, ...) {
 for(size_t n= 64;;) {
  room(b, n + 1);
  va_list args;
  va_start(args, format);
  n= (size_t)vsnprintf(b->data + b->size, b->cap - b->size, format, args);
  va_end(args);
  if(n >= b->cap - b->size) continue;
  b->size+= n;
  return;
 }
}
void quote(json *b, strview text) {
 room(b, text.size * 6 + 3);
 char *p= b->data + b->size;
 *p++= '"';
 for(size_t i= 0; i < text.size; ++i) {
  const char c= text.data[i];
  if((unsigned char)c < 32) {
   p+= sprintf(p, "\\u%04x", (unsigned)c);
   continue;
  }
  if(c == '"' || c == '\\') *p++= '\\';
  *p++= c;
 }
 *p++= '"';
 b->size= (size_t)(p - b->data);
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
static void trackenc(const trackref *t, json *b) {
 json j= {};
 add(&j, "{\"title\":");
 quote(&j, t->title);
 pair(&j, "author", t->author);
 add(&j, ",\"length\":%" PRId64, t->lenms);
 pair(&j, "identifier", t->ident);
 add(&j, ",\"isStream\":false");
 if(t->uri.size) pair(&j, "uri", t->uri);
 if(t->arturl.size) pair(&j, "artworkUrl", t->arturl);
 if(t->isrc.size) pair(&j, "isrc", t->isrc);
 pair(&j, "sourceName", t->srcname);
 add(&j, ",\"position\":%" PRId64 "}", t->posms);
 const size_t size= (j.size + 2) / 3 * 4;
 char *text= malloc(size + 1);
 base64enc((uint8_t *)text, (const uint8_t *)j.data, j.size);
 add(b, "\"");
 raw(b, (strview){text, size});
 add(b, "\"");
 free(text);
 free(j.data);
}
void puttrack(json *b, const trackref *t, strview encoded, bool options, strview userdata) {
 add(b, "{\"encoded\":");
 if(encoded.size) quote(b, encoded);
 else trackenc(t, b);
 add(b, ",\"info\":{\"identifier\":");
 quote(b, t->ident);
 add(b, ",\"isSeekable\":%s,\"author\":", yes(t->seekable));
 quote(b, t->author);
 add(b, ",\"length\":%" PRId64 ",\"isStream\":false,\"position\":%" PRId64 ",\"title\":", t->lenms, t->posms);
 quote(b, t->title);
 field(b, "uri", t->uri);
 field(b, "artworkUrl", t->arturl);
 field(b, "isrc", t->isrc);
 pair(b, "sourceName", t->srcname);
 add(b, "},\"pluginInfo\":{");
 for(size_t i= 0; options && i < t->dubcount; ++i) {
  const trackopt *item= &t->dubs[i];
  add(b, i ? ",{\"id\":" : "\"audioTracks\":[{\"id\":");
  quote(b, item->id);
  pair(b, "name", item->name);
  add(b, ",\"isDefault\":%s,\"isAutoDubbed\":%s", yes(item->main), yes(item->dubbed));
  add(b, i + 1 < t->dubcount ? "}" : "}]");
 }
 add(b, "},\"userData\":");
 raw(b, userdata.size ? userdata : textfrom("{}"));
 add(b, "}");
}
trackref *trackdec(strview encoded) {
 trackref *t= calloc(1, sizeof(*t) + encoded.size + 64);
 char *text= (char *)(t + 1);
 size_t size= 0;
 base64dec((uint8_t *)text, &size, (const uint8_t *)encoded.data, encoded.size);
 jdoc *doc= jparsein(text, size);
 defer jfree(doc);
 jval *root= jroot(doc);
 *t= (trackref){.title= jsonfield(root, "title"),
                .author= jsonfield(root, "author"),
                .ident= jsonfield(root, "identifier"),
                .srcname= jsonfield(root, "sourceName"),
                .uri= jsonfield(root, "uri"),
                .arturl= jsonfield(root, "artworkUrl"),
                .isrc= jsonfield(root, "isrc"),
                .lenms= jintv(jget(root, "length")),
                .posms= jintv(jget(root, "position"))};
 t->seekable= t->lenms > 0;
 if(t->ident.size && t->srcname.size) return t;
 free(t);
 return nullptr;
}
