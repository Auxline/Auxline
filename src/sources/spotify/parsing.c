// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "ascii.h"
#include "../metadata.h"
#include "catalog-limits.h"
#include "../../media/fetch/labels.h"
#include "parsing.h"
#include "internal/error.h"
#include "internal/source-url.h"
#include "../html.h"
#include "../json.h"
#include "../../media/fetch/results.h"
#include <stdio.h>
#include <string.h>
bool spotify_id_valid(strview identifier) {
 if(identifier.size != 22) return false;
 for(size_t index = 0; index < identifier.size; ++index)
  if(!ascii_alnum((unsigned char)identifier.data[index])) return false;
 return true;
}
static bool set_collection(results_builder *result, uint32_t kind, strview title, strview identifier, strview artwork, strview author) {
 char uri[96];
 const char *resource = kind == collection_album ? "album" : "playlist";
 const int length = snprintf(uri, sizeof(uri), "https://open.spotify.com/%s/%.*s", resource, (int)identifier.size, identifier.data);
 if(length <= 0 || (size_t)length >= sizeof(uri)) return false;
 collection_view collection = {
 .source_name = text_from("spotify"),
 .kind = kind,
 .flags = collection_has_kind | collection_has_id | collection_has_uri,
 .identifier = identifier,
 .uri = {uri, (size_t)length},
 .artwork_url = artwork,
 .author = author,
 };
 if(author.size) collection.flags |= collection_has_author;
 return results_set_collection(result, title, &collection);
}
static strview embed_artwork(yyjson_val *entity) {
 strview artwork = {};
 int64_t best = 0;
 yyjson_val *images = yyjson_obj_get(yyjson_obj_get(entity, "visualIdentity"), "image");
 for(size_t i = 0; i < yyjson_arr_size(images); ++i) {
  yyjson_val *image = yyjson_arr_get(images, i);
  strview url;
  int64_t width;
  if(json_string_view(yyjson_obj_get(image, "url"), &url) && artwork_ok(url) && url_has_authority(url.data, url.size) &&
     json_integer(yyjson_obj_get(image, "maxWidth"), 1, INT64_MAX, &width) && width > best) {
   artwork = url;
   best = width;
  }
 }
 return artwork;
}
static bool append_embed(results_builder *result, yyjson_val *entity, strview id, strview artwork, bool single) {
 strview title, author = {};
 int64_t duration;
 if(!spotify_id_valid(id) || !yyjson_is_true(yyjson_obj_get(entity, "isPlayable")) || !json_string_view(yyjson_obj_get(entity, "title"), &title) || !label_valid(title, 1024) ||
    !json_integer(yyjson_obj_get(entity, "duration"), 1, INT64_C(8'640'000'000), &duration))
  return true;
 char names[1024];
 size_t used = 0;
 if(single) {
  yyjson_val *artists = yyjson_obj_get(entity, "artists");
  for(size_t i = 0; i < yyjson_arr_size(artists); ++i) {
   strview name;
   if(!json_string_view(yyjson_obj_get(yyjson_arr_get(artists, i), "name"), &name) || !label_valid(name, sizeof(names))) continue;
   if(!artist_append(names, sizeof(names), &used, name)) break;
  }
  author = (strview){names, used};
 } else if(!json_string_view(yyjson_obj_get(entity, "subtitle"), &author)) return true;
 if(!label_valid(author, 1024)) return true;
 static constexpr char prefix[] = "https://open.spotify.com/track/";
 char uri[sizeof(prefix) - 1U + 22U];
 memcpy(uri, prefix, sizeof(prefix) - 1U);
 memcpy(uri + sizeof(prefix) - 1U, id.data, id.size);
 trackref track = {.seekable = true, .identifier = id, .source_name = text_from("spotify"), .title = title, .author = author, .uri = {uri, sizeof(uri)}, .length_ms = duration};
 if(artwork.size) {
  track.artwork_url = artwork;
  track.has_artwork_url = true;
 }
 return results_add_track(result, &track);
}
media_result embed_results(strview response, strview identifier, const char *kind, results_builder **out, media_error_view *error) {
 *out = nullptr;
 yyjson_doc *doc = json_parse(html_script_json(response, "<script id=\"__NEXT_DATA__\" type=\"application/json\">"));
 defer yyjson_doc_free(doc);
 yyjson_val *page = yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(doc), "props"), "pageProps");
 yyjson_val *entity = yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(page, "state"), "data"), "entity");
 if(!yyjson_equals_str(yyjson_obj_get(entity, "type"), kind) || !text_equal(json_field(entity, "id"), identifier))
  return error_set(error, media_rejected, error_network, "spotify public resource metadata is missing");
 const bool single = !strcmp(kind, "track");
 const bool album = !strcmp(kind, "album");
 results_builder *result = results_create(single ? load_track : load_playlist);
 if(!result) return error_oom(error);
 const strview artwork = embed_artwork(entity);
 bool ok = true;
 if(single) ok = append_embed(result, entity, identifier, artwork, true);
 else {
  strview title, author = {};
  yyjson_val *items = yyjson_obj_get(entity, "trackList");
  const size_t count = yyjson_arr_size(items);
  if(!json_string_view(yyjson_obj_get(entity, "title"), &title) || !label_valid(title, 1024) || !yyjson_is_arr(items)) {
   results_free(result);
   return error_set(error, media_rejected, error_network, "spotify public collection metadata is missing");
  }
  if(!json_string_view(yyjson_obj_get(entity, "subtitle"), &author) || !label_valid(author, 1024)) author = (strview){};
  ok = set_collection(result, album ? collection_album : collection_playlist, title, identifier, artwork, author);
  for(size_t i = 0; ok && i < count && i < collection_max; ++i) {
   yyjson_val *item = yyjson_arr_get(items, i);
   strview uri;
   if(!yyjson_equals_str(yyjson_obj_get(item, "entityType"), "track") || !json_string_view(yyjson_obj_get(item, "uri"), &uri) || uri.size != 36 ||
      memcmp(uri.data, "spotify:track:", 14))
    continue;
   ok = append_embed(result, item, (strview){uri.data + 14, uri.size - 14}, artwork, false);
  }
  results_set_partial(result, !album || results_count(result) < count);
 }
 if(!ok) {
  results_free(result);
  return error_oom(error);
 }
 *out = result;
 return result_ok;
}
