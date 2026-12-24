// SPDX-License-Identifier: Apache-2.0
#include "encoded.h"
#include "crypto.h"
#include "json.h"
#include <stddefer.h>
void trackencode(const trackref *t, json *b) {
 json j = {};
 add(&j, "{\"title\":");
 quote(&j, t->title);
 pair(&j, "author", t->author);
 add(&j, ",\"length\":%" PRId64, t->length_ms);
 pair(&j, "identifier", t->identifier);
 add(&j, ",\"isStream\":false");
 if(t->uri.size) pair(&j, "uri", t->uri);
 if(t->artworkurl.size) pair(&j, "artworkUrl", t->artworkurl);
 if(t->isrc.size) pair(&j, "isrc", t->isrc);
 pair(&j, "sourceName", t->sourcename);
 add(&j, ",\"position\":%" PRId64 "}", t->position_ms);
 const size_t size = (j.size + 2) / 3 * 4;
 char *text = malloc(size + 1);
 base64enc((uint8_t *)text, (const uint8_t *)j.data, j.size);
 add(b, "\"");
 raw(b, (strview){text, size});
 add(b, "\"");
 free(text);
 free(j.data);
}
trackref *trackdecode(strview encoded) {
 trackref *t = calloc(1, sizeof(*t) + encoded.size + 64);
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
                 .position_ms = jintv(jget(root, "position"))};
 t->seekable = t->length_ms > 0;
 if(t->identifier.size && t->sourcename.size) return t;
 free(t);
 return nullptr;
}
