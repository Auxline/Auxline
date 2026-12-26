// SPDX-License-Identifier: Apache-2.0
#include "encoded.h"
#include "crypto.h"
#include "json.h"
#include <stddefer.h>
void trackenc(const trackref *t, json *b) {
 json j = {};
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
 const size_t size = (j.size + 2) / 3 * 4;
 char *text = malloc(size + 1);
 base64enc((uint8_t *)text, (const uint8_t *)j.data, j.size);
 add(b, "\"");
 raw(b, (strview){text, size});
 add(b, "\"");
 free(text);
 free(j.data);
}
trackref *trackdec(strview encoded) {
 trackref *t = calloc(1, sizeof(*t) + encoded.size + 64);
 char *text = (char *)(t + 1);
 size_t size = 0;
 base64dec((uint8_t *)text, &size, (const uint8_t *)encoded.data, encoded.size);
 jdoc *doc = jparsein(text, size);
 defer jfree(doc);
 jval *root = jroot(doc);
 *t = (trackref){.title = jsonfield(root, "title"),
                 .author = jsonfield(root, "author"),
                 .ident = jsonfield(root, "identifier"),
                 .srcname = jsonfield(root, "sourceName"),
                 .uri = jsonfield(root, "uri"),
                 .arturl = jsonfield(root, "artworkUrl"),
                 .isrc = jsonfield(root, "isrc"),
                 .lenms = jintv(jget(root, "length")),
                 .posms = jintv(jget(root, "position"))};
 t->seekable = t->lenms > 0;
 if(t->ident.size && t->srcname.size) return t;
 free(t);
 return nullptr;
}
