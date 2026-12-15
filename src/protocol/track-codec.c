// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "track-codec.h"
#include <openssl/evp.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>
static constexpr size_t max_track_bytes = encoded_limit / 4U * 3U;
struct DecodedTrack {
 trackref view;
 char storage[];
};
bool track_range_ok(const trackref *track) { return text_fits(track->identifier, max_track_bytes) && text_fits(track->uri, max_track_bytes) && track_bounds(track); }
static bool track_valid(const trackref *track) {
 return track_range_ok(track) && text_fits(track->title, max_track_bytes) && track->title.size && text_fits(track->author, max_track_bytes) && track->identifier.size &&
        text_fits(track->source_name, max_track_bytes) && track->source_name.size && (!track->has_artwork_url || text_fits(track->artwork_url, max_track_bytes)) &&
        (!track->has_isrc || text_fits(track->isrc, max_track_bytes)) && track->length_ms >= 0 && track->position_ms >= 0 &&
        track->seekable == (!track->stream && track->length_ms > 0);
}
static bool add_text(yyjson_mut_doc *doc, yyjson_mut_val *object, const char *key, strview text) {
 return yyjson_mut_obj_add_strn(doc, object, key, text.data != nullptr ? text.data : "", text.size);
}
codecrc track_encode(const trackref *track, char **out, size_t *out_size) {
 *out = nullptr;
 *out_size = 0;
 if(!track_valid(track)) return codec_invalid;
 yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
 yyjson_mut_val *root = doc != nullptr ? yyjson_mut_obj(doc) : nullptr;
 bool ok = root != nullptr;
 if(ok) {
  yyjson_mut_doc_set_root(doc, root);
  ok =
  add_text(doc, root, "title", track->title) && add_text(doc, root, "author", track->author) && yyjson_mut_obj_add_int(doc, root, "length", track->length_ms) &&
  add_text(doc, root, "identifier", track->identifier) && yyjson_mut_obj_add_bool(doc, root, "isStream", track->stream) &&
  (!track->duration_verified || yyjson_mut_obj_add_bool(doc, root, "verified", true)) && (!track->uri.size || add_text(doc, root, "uri", track->uri)) &&
  (!track->has_artwork_url || add_text(doc, root, "artworkUrl", track->artwork_url)) && (!track->has_isrc || add_text(doc, root, "isrc", track->isrc)) &&
  add_text(doc, root, "sourceName", track->source_name) && yyjson_mut_obj_add_int(doc, root, "position", track->position_ms) &&
  (!track->has_source_range || (yyjson_mut_obj_add_int(doc, root, "sourceStart", track->source_start_ms) && yyjson_mut_obj_add_int(doc, root, "sourceEnd", track->source_end_ms)));
 }
 size_t json_size = 0;
 char *json = ok ? yyjson_mut_write_opts(doc, 0, nullptr, &json_size, nullptr) : nullptr;
 yyjson_mut_doc_free(doc);
 if(!json) return codec_nomem;
 if(json_size > max_track_bytes) {
  free(json);
  return codec_invalid;
 }
 const size_t length = (json_size + 2U) / 3U * 4U;
 char *encoded = malloc(length + 1U);
 if(!encoded) {
  free(json);
  return codec_nomem;
 }
 EVP_EncodeBlock((unsigned char *)encoded, (const unsigned char *)json, json_size);
 free(json);
 *out = encoded;
 *out_size = length;
 return codec_ok;
}
static unsigned int base64_value(unsigned char c) {
 if(c >= 'A' && c <= 'Z') return (unsigned int)(c - 'A');
 if(c >= 'a' && c <= 'z') return (unsigned int)(c - 'a' + 26);
 if(ascii_digit(c)) return (unsigned int)(c - '0' + 52);
 if(c == '+') return 62;
 if(c == '/') return 63;
 return 64;
}
static bool decode_base64(strview encoded, unsigned char *binary, size_t *size) {
 size_t padding = (encoded.data[encoded.size - 1] == '=' ? 1 : 0) + (encoded.data[encoded.size - 2] == '=' ? 1 : 0);
 const size_t content = encoded.size - padding;
 const size_t expected_size = encoded.size / 4U * 3U;
 if(base64_value((unsigned char)encoded.data[0]) >= 64) return false;
 const unsigned int last = base64_value((unsigned char)encoded.data[content - 1]);
 if(last >= 64 || (padding == 1 && (last & 3u)) || (padding == 2 && (last & 15u))) return false;
 int decoded = EVP_DecodeBlock(binary, (const unsigned char *)encoded.data, encoded.size);
 if(decoded < 0 || (size_t)decoded != expected_size) return false;
 if(memchr(encoded.data, '=', content)) return false;
 *size = expected_size - padding;
 return true;
}
static bool read_text(yyjson_val *root, const char *key, bool required, bool *present, strview *out) {
 yyjson_val *value = yyjson_obj_get(root, key);
 if(present) *present = value != nullptr;
 if(!value) return !required;
 if(!yyjson_is_str(value)) return false;
 const strview text = {yyjson_get_str(value), yyjson_get_len(value)};
 if(memchr(text.data, 0, text.size)) return false;
 *out = text;
 return true;
}
static bool read_int(yyjson_val *root, const char *key, bool required, bool *present, int64_t *out) {
 yyjson_val *value = yyjson_obj_get(root, key);
 if(present) *present = value != nullptr;
 if(!value) return !required;
 if(!yyjson_is_int(value) || yyjson_get_sint(value) < 0) return false;
 *out = yyjson_get_sint(value);
 return true;
}
codecrc track_decode(strview encoded, DecodedTrack **out) {
 *out = nullptr;
 if(!encoded.size || encoded.size > encoded_limit || encoded.size % 4 != 0) return codec_invalid;
 const size_t capacity = encoded.size / 4 * 3 + YYJSON_PADDING_SIZE;
 DecodedTrack *track = calloc(1, sizeof(*track) + capacity);
 if(!track) return codec_nomem;
 size_t size = 0;
 if(!decode_base64(encoded, (unsigned char *)track->storage, &size)) {
  free(track);
  return codec_invalid;
 }
 memset(track->storage + size, 0, YYJSON_PADDING_SIZE);
 yyjson_doc *doc = yyjson_read_opts(track->storage, size, YYJSON_READ_INSITU, nullptr, nullptr);
 yyjson_val *root = yyjson_doc_get_root(doc);
 if(!yyjson_is_obj(root)) {
  yyjson_doc_free(doc);
  free(track);
  return codec_invalid;
 }
 trackref *view = &track->view;
 yyjson_val *stream = yyjson_obj_get(root, "isStream");
 bool has_end = false;
 const bool ok = read_text(root, "title", true, nullptr, &view->title) && read_text(root, "author", true, nullptr, &view->author) &&
                 read_int(root, "length", true, nullptr, &view->length_ms) && read_text(root, "identifier", true, nullptr, &view->identifier) && yyjson_is_bool(stream) &&
                 read_text(root, "uri", false, nullptr, &view->uri) && read_text(root, "artworkUrl", false, &view->has_artwork_url, &view->artwork_url) &&
                 read_text(root, "isrc", false, &view->has_isrc, &view->isrc) && read_text(root, "sourceName", true, nullptr, &view->source_name) &&
                 read_int(root, "position", true, nullptr, &view->position_ms) && read_int(root, "sourceStart", false, &view->has_source_range, &view->source_start_ms) &&
                 read_int(root, "sourceEnd", false, &has_end, &view->source_end_ms);
 if(ok) {
  view->stream = yyjson_get_bool(stream);
  view->seekable = !view->stream && view->length_ms > 0;
  view->duration_verified = view->seekable && yyjson_get_bool(yyjson_obj_get(root, "verified"));
 }
 yyjson_doc_free(doc);
 if(!ok || view->has_source_range != has_end || !track_valid(view)) {
  free(track);
  return codec_invalid;
 }
 *out = track;
 return codec_ok;
}
const trackref *decoded_view(const DecodedTrack *track) { return &track->view; }
