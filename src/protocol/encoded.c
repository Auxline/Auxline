// SPDX-License-Identifier: Apache-2.0
#include "encoded.h"
#include "json.h"
#include <openssl/base64.h>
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
 if(t->surelen) add(&j, ",\"verified\":true");
 if(t->uri.size) field(&j, "uri", t->uri);
 if(t->artworkurl.size) field(&j, "artworkUrl", t->artworkurl);
 if(t->isrc.size) field(&j, "isrc", t->isrc);
 field(&j, "sourceName", t->sourcename);
 add(&j, ",\"position\":%" PRId64 "}", t->position_ms);
 const size_t size = (j.size + 2) / 3 * 4;
 char *text = malloc(size + 1);
 if(text) EVP_EncodeBlock((uint8_t *)text, (const uint8_t *)j.data, j.size);
 add(b, "\"");
 raw(b, (strview){text, text ? size : 0});
 add(b, "\"");
 free(text);
 free(j.data);
}
trackref *trackdecode(strview encoded) {
 const size_t room = encoded.size / 4 * 3;
 trackref *t = calloc(1, sizeof(*t) + room + YYJSON_PADDING_SIZE);
 if(!t) return nullptr;
 char *text = (char *)(t + 1);
 size_t size = 0;
 EVP_DecodeBase64((uint8_t *)text, &size, room, (const uint8_t *)encoded.data, encoded.size);
 yyjson_doc *doc = yyjson_read_opts(text, size, YYJSON_READ_INSITU, nullptr, nullptr);
 defer yyjson_doc_free(doc);
 yyjson_val *root = yyjson_doc_get_root(doc);
 *t = (trackref){.title = jsonfield(root, "title"),
                 .author = jsonfield(root, "author"),
                 .identifier = jsonfield(root, "identifier"),
                 .sourcename = jsonfield(root, "sourceName"),
                 .uri = jsonfield(root, "uri"),
                 .artworkurl = jsonfield(root, "artworkUrl"),
                 .isrc = jsonfield(root, "isrc"),
                 .length_ms = yyjson_get_sint(yyjson_obj_get(root, "length")),
                 .position_ms = yyjson_get_sint(yyjson_obj_get(root, "position")),
                 .stream = yyjson_get_bool(yyjson_obj_get(root, "isStream"))};
 t->seekable = !t->stream && t->length_ms > 0;
 t->surelen = t->seekable && yyjson_get_bool(yyjson_obj_get(root, "verified"));
 if(t->identifier.size && t->sourcename.size) return t;
 free(t);
 return nullptr;
}
