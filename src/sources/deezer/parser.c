// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "../metadata.h"
#include "catalog-limits.h"
#include "parser.h"
#include "fields.h"
#include "../../media/fetch/labels.h"
#include "internal/error.h"
#include "../json.h"
#include "../../media/fetch/results.h"
#include <stdckdint.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static bool no_resource(yyjson_val *response) {
 if(yyjson_obj_get(response, "id")) return false;
 yyjson_val *error = yyjson_obj_get(response, "error");
 if(!yyjson_is_obj(error)) return false;
 int64_t code = 0;
 return json_integer(yyjson_obj_get(error, "code"), 800, 800, &code);
}
static bool paging_ok(yyjson_val *page) {
 yyjson_val *total = yyjson_obj_get(page, "total");
 yyjson_val *next = yyjson_obj_get(page, "next");
 return (!total || yyjson_is_uint(total)) && (!next || yyjson_is_null(next) || yyjson_is_str(next));
}
static bool has_more(yyjson_val *page, size_t scanned) {
 const yyjson_val *total = yyjson_obj_get(page, "total");
 return (yyjson_is_uint(total) && yyjson_get_uint(total) > (uint64_t)scanned) || json_field(page, "next").size != 0;
}
static bool append_track(results_builder *result, yyjson_val *item, strview artwork, bool unique) {
 char id_buffer[21];
 char uri[64];
 char isrc[13];
 strview id;
 if(!deezer_item_id(item, id_buffer, &id) || (unique && results_has_id(result, id))) return true;
 trackref track;
 if(!deezer_parse_track(item, id, &track, uri, isrc)) return true;
 if(!track.has_artwork_url && artwork.size) {
  track.artwork_url = artwork;
  track.has_artwork_url = true;
 }
 return results_add_track(result, &track);
}
static bool append_tracks(results_builder *result, yyjson_val *items, size_t scan_limit, strview artwork, bool search) {
 const size_t count = yyjson_arr_size(items);
 const size_t limit = search ? search_max : collection_max;
 for(size_t i = 0; i < count && i < scan_limit && results_count(result) < limit; ++i)
  if(!append_track(result, yyjson_arr_get(items, i), artwork, search)) return false;
 return true;
}
static bool set_collection(deezer_result *result, yyjson_val *metadata, strview resource_kind, strview title, strview identifier, strview artwork, bool has_track_total,
                           uint64_t total_tracks) {
 char uri[96];
 const int uri_length = snprintf(uri, sizeof(uri), "https://www.deezer.com/%.*s/%.*s", (int)resource_kind.size, resource_kind.data, (int)identifier.size, identifier.data);
 if(uri_length <= 0 || (size_t)uri_length >= sizeof(uri)) return false;
 collection_view collection = {.identifier = identifier,
                               .uri = text_view(uri, (size_t)uri_length),
                               .source_name = text_view("deezer", 6),
                               .artwork_url = artwork,
                               .flags = collection_has_id | collection_has_uri};
 strview provider_kind = text_view(nullptr, 0);
 if(json_string_view(yyjson_obj_get(metadata, "type"), &provider_kind)) {
  if(text_is(provider_kind, "album")) {
   collection.kind = collection_album;
   collection.flags |= collection_has_kind;
  } else if(text_is(provider_kind, "playlist")) {
   collection.kind = collection_playlist;
   collection.flags |= collection_has_kind;
  }
 }
 yyjson_val *author = nullptr;
 if(provider_kind.data) {
  author = text_is(provider_kind, "album") ? yyjson_obj_get(metadata, "artist") : yyjson_obj_get(metadata, "creator");
 } else {
  yyjson_val *artist = yyjson_obj_get(metadata, "artist");
  author = yyjson_is_obj(artist) ? artist : yyjson_obj_get(metadata, "creator");
 }
 strview name;
 if(json_string_view(yyjson_obj_get(author, "name"), &name) && label_valid(name, 512)) {
  collection.author = name;
  collection.flags |= collection_has_author;
 }
 strview link;
 if(json_string_view(yyjson_obj_get(author, "link"), &link) && artwork_ok(link)) { collection.author_url = link; }
 if(has_track_total) {
  collection.total_tracks = total_tracks;
  collection.flags |= collection_total;
 }
 return results_set_collection(result->builder, title, &collection);
}
media_result deezer_track_results(strview body, strview identifier, results_builder **out, media_error_view *error) {
 *out = nullptr;
 if(!deezer_valid_id(identifier)) return error_bad_media(error, "invalid deezer response");
 yyjson_doc *document = json_parse(body);
 defer yyjson_doc_free(document);
 yyjson_val *metadata = yyjson_doc_get_root(document);
 if(!yyjson_is_obj(metadata)) return error_set(error, op_failed, error_network, "deezer returned invalid track metadata");
 if(yyjson_obj_get(metadata, "error")) {
  if(!no_resource(metadata)) return error_set(error, op_failed, error_network, "deezer returned a track lookup error");
  *out = results_create(load_track);
  return *out ? result_ok : error_oom(error);
 }
 if(!deezer_kind_matches(metadata, text_view("track", 5))) return error_bad_media(error, "invalid deezer response");
 char id_buffer[21];
 strview returned_id;
 if(!deezer_item_id(metadata, id_buffer, &returned_id) || !text_equal(returned_id, identifier)) return error_bad_media(error, "deezer returned a different track");
 yyjson_val *readable = yyjson_obj_get(metadata, "readable");
 if(readable && !yyjson_is_bool(readable)) return error_bad_media(error, "invalid deezer response");
 if(readable && yyjson_is_false(readable)) return error_access_denied(error, "deezer track is unavailable");
 results_builder *result = results_create(load_track);
 if(!result) return error_oom(error);
 char uri[64];
 char isrc[13];
 trackref track;
 if(!deezer_parse_track(metadata, identifier, &track, uri, isrc)) {
  results_free(result);
  return error_set(error, op_failed, error_network, "deezer returned incomplete track metadata");
 }
 if(!results_add_track(result, &track)) {
  results_free(result);
  return error_oom(error);
 }
 *out = result;
 return result_ok;
}
media_result deezer_search_results(strview body, results_builder **out, media_error_view *error) {
 *out = nullptr;
 yyjson_doc *document = json_parse(body);
 defer yyjson_doc_free(document);
 yyjson_val *metadata = yyjson_doc_get_root(document);
 yyjson_val *items = yyjson_obj_get(metadata, "data");
 if(!yyjson_is_obj(metadata) || yyjson_obj_get(metadata, "error") || !yyjson_is_arr(items))
  return error_set(error, op_failed, error_network, "deezer returned invalid search metadata");
 results_builder *result = results_create(load_search);
 if(!result) return error_oom(error);
 if(!append_tracks(result, items, SIZE_MAX, (strview){}, true)) {
  results_free(result);
  return error_oom(error);
 }
 *out = result;
 return result_ok;
}
media_result deezer_parse_list(strview body, strview resource_kind, strview identifier, deezer_result *result, media_error_view *error) {
 if(!deezer_valid_id(identifier)) return error_bad_media(error, "invalid deezer response");
 yyjson_doc *document = json_parse(body);
 defer yyjson_doc_free(document);
 yyjson_val *metadata = yyjson_doc_get_root(document);
 if(!yyjson_is_obj(metadata)) return error_bad_media(error, "invalid deezer response");
 if(yyjson_obj_get(metadata, "error")) {
  if(!no_resource(metadata)) return error_set(error, op_failed, error_network, "deezer collection request failed");
  result->builder = results_create(load_playlist);
  return result->builder ? result_ok : error_oom(error);
 }
 yyjson_val *tracks = yyjson_obj_get(metadata, "tracks");
 yyjson_val *items = yyjson_obj_get(tracks, "data");
 strview title;
 char id_buffer[21];
 strview returned_id;
 if(!deezer_kind_matches(metadata, resource_kind) || !deezer_item_id(metadata, id_buffer, &returned_id) || !text_equal(returned_id, identifier) ||
    !json_string_view(yyjson_obj_get(metadata, "title"), &title) || !label_valid(title, 1024) || !yyjson_is_obj(tracks) || yyjson_obj_get(tracks, "error") ||
    !yyjson_is_arr(items) || !paging_ok(tracks))
  return error_bad_media(error, "incomplete deezer collection metadata");
 result->builder = results_create(load_playlist);
 if(!result->builder) return error_oom(error);
 const strview artwork = deezer_artwork(metadata, text_is(resource_kind, "album"));
 yyjson_val *count = yyjson_obj_get(metadata, "nb_tracks");
 int64_t parsed_count = 0;
 const bool has_count = json_integer(count, 0, INT64_C(9'007'199'254'740'991), &parsed_count);
 const bool list_count_ok = !count || has_count;
 result->total_tracks = has_count ? (uint64_t)parsed_count : 0;
 if(artwork.size) {
  result->artwork = malloc(artwork.size);
  if(!result->artwork) return error_oom(error);
  memcpy(result->artwork, artwork.data, artwork.size);
  result->artwork_size = artwork.size;
 }
 if(!(list_count_ok ? set_collection(result, metadata, resource_kind, title, identifier, artwork, has_count, result->total_tracks)
                    : results_set_collection(result->builder, title, nullptr)))
  return error_oom(error);
 const size_t offset = yyjson_arr_size(items);
 result->offset = offset;
 result->more = has_more(tracks, offset) || result->total_tracks > (uint64_t)offset;
 return append_tracks(result->builder, items, collection_max, artwork, false) ? result_ok : error_oom(error);
}
media_result deezer_list_page(strview body, deezer_result *result, media_error_view *error) {
 yyjson_doc *document = json_parse(body);
 defer yyjson_doc_free(document);
 yyjson_val *page = yyjson_doc_get_root(document);
 yyjson_val *items = yyjson_obj_get(page, "data");
 if(!yyjson_is_obj(page) || !yyjson_is_arr(items) || yyjson_arr_size(items) > collection_cap || yyjson_obj_get(page, "error") || !paging_ok(page))
  return error_bad_media(error, "invalid deezer response");
 const size_t entry_count = yyjson_arr_size(items);
 if(entry_count) {
  const size_t limit = result->offset < collection_max ? collection_max - result->offset : 0;
  if(!append_tracks(result->builder, items, limit, text_view(result->artwork, result->artwork_size), false)) return error_oom(error);
  size_t next_offset;
  if(ckd_add(&next_offset, result->offset, entry_count)) return error_bad_media(error, "deezer collection offset overflow");
  result->offset = next_offset;
  result->more = has_more(page, result->offset) || result->total_tracks > (uint64_t)result->offset;
 }
 return result_ok;
}
