// SPDX-License-Identifier: Apache-2.0
#include "catalog-limits.h"
#include "parser.h"
#include "../search-internal.h"
#include "../json.h"
#include "internal/error.h"
media_result apple_parse_catalog(yyjson_doc *document, const apple_resource *resource, results_builder **out, media_error_view *error) {
 yyjson_val *item = yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(document), "data"), 0);
 yyjson_val *attributes = yyjson_obj_get(item, "attributes");
 const bool single = resource->kind == apple_song;
 results_builder *result = results_create(single ? load_track : load_playlist);
 bool ok = result != nullptr;
 if(ok && single) ok = apple_track(result, item);
 else if(ok) {
  yyjson_val *tracks = yyjson_obj_get(yyjson_obj_get(item, "relationships"), "tracks");
  yyjson_val *items = yyjson_obj_get(tracks, "data");
  const size_t count = yyjson_arr_size(items);
  for(size_t index = 0; ok && index < count && results_count(result) < collection_max; ++index) ok = apple_track(result, yyjson_arr_get(items, index));
  const bool album = resource->kind == apple_album;
  strview name, author;
  char artwork_url[search_url_len];
  collection_view collection = {.kind = album ? collection_album : collection_playlist,
                                .flags = collection_has_kind | collection_has_id,
                                .source_name = text_from("applemusic"),
                                .identifier = resource->identifier};
  const strview uri = json_field(attributes, "url");
  if(uri.size) {
   collection.uri = uri;
   collection.flags |= collection_has_uri;
  }
  if(search_label(yyjson_obj_get(attributes, album ? "artistName" : "curatorName"), &author)) {
   collection.author = author;
   collection.flags |= collection_has_author;
  }
  collection.artwork_url = apple_artwork(attributes, artwork_url);
  int64_t total;
  if(json_integer(yyjson_obj_get(attributes, "trackCount"), 0, INT64_MAX, &total)) {
   collection.total_tracks = (uint64_t)total;
   collection.flags |= collection_total;
  }
  if(ok && results_count(result) && search_label(yyjson_obj_get(attributes, "name"), &name)) {
   ok = results_set_collection(result, name, &collection);
   results_set_partial(result, results_count(result) < count || yyjson_obj_get(tracks, "next"));
  }
 }
 const bool empty = ok && !results_count(result);
 yyjson_doc_free(document);
 if(!ok || empty) {
  results_free(result);
  return empty ? error_bad_media(error, "apple music catalog metadata is missing") : error_oom(error);
 }
 *out = result;
 return result_ok;
}
