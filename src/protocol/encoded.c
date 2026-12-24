// SPDX-License-Identifier: Apache-2.0
#include "encoded.h"
#include "crypto.h"
#include "json.h"
#include <stddefer.h>
static void field(json *b, const char *key, strview value) {
 add(b, ",\"%s\":", key);
 quote(b, value);
}
void trackencode(const trackref *t, json *b) {
 json j = {};
 add(&j, "{\"title\":");
 quote(&j, t->title);
 field(&j, "author", t->author);
 add(&j, ",\"length\":%" PRId64, t->length_ms);
 field(&j, "identifier", t->identifier);
 add(&j, ",\"isStream\":%s", yes(t->stream));
 if(t->uri.size) field(&j, "uri", t->uri);
 if(t->artworkurl.size) field(&j, "artworkUrl", t->artworkurl);
 if(t->isrc.size) field(&j, "isrc", t->isrc);
 field(&j, "sourceName", t->sourcename);
 add(&j, ",\"position\":%" PRId64 "}", t->position_ms);
 const size_t size = (j.size + 2) / 3 * 4;
 char *text = malloc(size + 1);
 if(text) base64enc((uint8_t *)text, (const uint8_t *)j.data, j.size);
 add(b, "\"");
 raw(b, (strview){text, text ? size : 0});
 add(b, "\"");
 free(text);
 free(j.data);
}
trackref *trackdecode(strview encoded) {
 const size_t room = encoded.size / 4 * 3;
 trackref *t = calloc(1, sizeof(*t) + room + 64);
 if(!t) return nullptr;
 char *text = (char *)(t + 1);
 size_t size = 0;
 base64dec((uint8_t *)text, &size, (const uint8_t *)encoded.data, encoded.size);
 jdoc *doc = jparsein(text, size);
 defer jfree(doc);
 jval *root = jroot(doc);
 *t = (trackref){.title = jsonfield(root, "title"),
                 .author = jsonfield(root, "author"),
                 .identifier = jsonfield(root, "identifier"),
                 .sourcename = jsonfield(root, "sourceName"),
                 .uri = jsonfield(root, "uri"),
                 .artworkurl = jsonfield(root, "artworkUrl"),
                 .isrc = jsonfield(root, "isrc"),
                 .length_ms = jintv(jget(root, "length")),
                 .position_ms = jintv(jget(root, "position")),
                 .stream = jistrue(jget(root, "isStream"))};
 t->seekable = !t->stream && t->length_ms > 0;
 if(t->identifier.size && t->sourcename.size) return t;
 free(t);
 return nullptr;
}
