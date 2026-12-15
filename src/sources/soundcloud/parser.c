// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "text-pack.h"
#include "../metadata.h"
#include "../search-internal.h"
#include "parser.h"
#include "api.h"
#include "links.h"
#include "catalog-limits.h"
#include "../../media/fetch/labels.h"
#include "../html.h"
#include "../json.h"
#include "../../media/fetch/results.h"
#include "internal/error.h"
#include <yyjson.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static strview track_link(yyjson_val *node, char link[permalink_max + 1U]) {
 size_t size;
 return norm_permalink(json_field(node, "permalink_url"), link, permalink_max + 1U, &size) ? text_view(link, size) : (strview){};
}
static bool parse_track(yyjson_val *node, trackref *track, char isrc[13], strview link, bool search, bool *denied) {
 if(denied) *denied = false;
 if(!link.size || !yyjson_equals_str(yyjson_obj_get(node, "kind"), "track")) return false;
 if(search) {
  yyjson_val *policy = yyjson_obj_get(node, "policy");
  if((policy || yyjson_is_false(yyjson_obj_get(node, "streamable"))) && !sc_playable(policy)) return false;
 } else if(yyjson_obj_get(node, "errors") || yyjson_obj_get(node, "error")) {
  return false;
 }
 strview urn, title, uploader, author;
 int64_t length;
 if(!json_string_view(yyjson_obj_get(node, "urn"), &urn) || !sc_urn_valid(urn) || !search_label(yyjson_obj_get(node, "title"), &title) ||
    !json_integer(yyjson_obj_get(node, "duration"), 1, INT64_C(8'640'000'000), &length) || !search_label(yyjson_obj_get(yyjson_obj_get(node, "user"), "username"), &uploader))
  return false;
 if(!yyjson_equals_str(yyjson_obj_get(node, "sharing"), "public")) {
  if(denied) *denied = true;
  return false;
 }
 if(!search_label(yyjson_obj_get(node, "metadata_artist"), &author)) author = uploader;
 *track = track_base("soundcloud", urn, title, author, length);
 track->uri = link;
 const strview artwork = json_field(node, "artwork_url");
 if(search ? search_https_url(artwork, "https://") : artwork_ok(artwork)) {
  track->artwork_url = artwork;
  track->has_artwork_url = true;
 }
 yyjson_val *code = yyjson_obj_get(yyjson_obj_get(node, "publisher_metadata"), "isrc");
 if(!search && !yyjson_is_str(code)) code = yyjson_obj_get(node, "isrc");
 search_set_isrc(track, code, isrc);
 return true;
}
bool sc_track(results_builder *builder, yyjson_val *item) {
 trackref track;
 char isrc[13], link[permalink_max + 1U];
 return !parse_track(item, &track, isrc, track_link(item, link), true, nullptr) || results_add_track(builder, &track);
}
static bool item_id(yyjson_val *item, uint64_t *id) { return json_uint(yyjson_obj_get(item, "id"), id) && *id != 0; }
typedef struct sc_item {
 uint64_t id;
 trackref track;
 char *storage;
} sc_item;
static bool item_parse(sc_item *item, yyjson_val *node) {
 trackref track;
 char isrc[13], uri[permalink_max + 1U];
 if(!parse_track(node, &track, isrc, track_link(node, uri), false, nullptr)) return true;
 strview *fields[] = {&track.identifier, &track.title, &track.author, &track.uri, &track.artwork_url, &track.isrc};
 char *storage;
 if(!pack_text(&storage, fields, _Countof(fields), false, false)) return false;
 item->track = track;
 item->storage = storage;
 return true;
}
static void items_free(sc_item *items, size_t count) {
 for(size_t i = 0; i < count; ++i) free(items[i].storage);
 free(items);
}
typedef struct sc_batch {
 uint64_t ids[50];
 size_t count, begin, end;
 sc_item *items;
 cancel_check is_cancelled;
 void *cancel_context;
 media_result status;
 media_error_view error;
} sc_batch;
static int fetch_batch(void *context) {
 sc_batch *batch = context;
 yyjson_doc *document = nullptr;
 batch->status = sc_fetch_tracks(batch->ids, batch->count, nullptr, batch->is_cancelled, batch->cancel_context, &document, &batch->error);
 if(batch->status == result_ok) {
  size_t index, max;
  yyjson_val *candidate;
  yyjson_arr_foreach(yyjson_doc_get_root(document), index, max, candidate) {
   uint64_t actual;
   if(!item_id(candidate, &actual)) continue;
   for(size_t i = batch->begin; i < batch->end && batch->status == result_ok; ++i) {
    sc_item *item = &batch->items[i];
    if(item->id != actual || item->storage) continue;
    if(!item_parse(item, candidate)) batch->status = error_oom(&batch->error);
   }
   if(batch->status != result_ok) break;
  }
 }
 yyjson_doc_free(document);
 return 0;
}
static media_result append_batch(results_builder *result, sc_batch *batch, media_error_view *error) {
 for(size_t i = batch->begin; i < batch->end; ++i) {
  sc_item *item = &batch->items[i];
  if(!item->storage) continue;
  if(!results_add_track(result, &item->track)) return error_oom(error);
  free(item->storage);
  item->storage = nullptr;
 }
 return result_ok;
}
static media_result parse_collection(yyjson_doc **document, yyjson_val *node, strview permalink, cancel_check is_cancelled, void *cancel_context, results_builder **out,
                                     media_error_view *error) {
 if(!yyjson_equals_str(yyjson_obj_get(node, "sharing"), "public")) return error_access_denied(error, "soundcloud collection is not public");
 strview title, uri;
 char normalized[permalink_max + 1U], identifier[48];
 size_t norm_length;
 uint64_t id;
 yyjson_val *items = yyjson_obj_get(node, "tracks");
 if(!yyjson_equals_str(yyjson_obj_get(node, "kind"), "playlist") || !item_id(node, &id) || !yyjson_is_arr(items) || !search_label(yyjson_obj_get(node, "title"), &title) ||
    !json_string_view(yyjson_obj_get(node, "permalink_url"), &uri) || !norm_permalink(uri, normalized, sizeof(normalized), &norm_length) || norm_length != permalink.size ||
    memcmp(normalized, permalink.data, norm_length)) {
  return error_bad_media(error, "invalid soundcloud response");
 }
 const int length = snprintf(identifier, sizeof(identifier), "soundcloud:playlists:%" PRIu64, id);
 if(length <= 0 || (size_t)length >= sizeof(identifier)) return result_bad_arg;
 const size_t available = yyjson_arr_size(items);
 uint64_t total = available;
 json_uint(yyjson_obj_get(node, "track_count"), &total);
 collection_view collection = {.kind = yyjson_is_true(yyjson_obj_get(node, "is_album")) ? collection_album : collection_playlist,
                               .flags = collection_has_kind | collection_has_id | collection_has_uri | collection_total,
                               .source_name = {"soundcloud", 10},
                               .identifier = {identifier, (size_t)length},
                               .uri = {normalized, norm_length},
                               .total_tracks = total};
 strview optional;
 if(json_string_view(yyjson_obj_get(node, "artwork_url"), &optional) && artwork_ok(optional)) collection.artwork_url = optional;
 if(search_label(yyjson_obj_get(yyjson_obj_get(node, "user"), "username"), &optional)) {
  collection.author = optional;
  collection.flags |= collection_has_author;
 }
 results_builder *result = results_create(load_playlist);
 sc_item *entries = nullptr;
 size_t remaining = 0;
 media_result status = result_ok;
 if(!results_set_collection(result, title, &collection)) goto oom;
 const size_t limit = available < collection_max ? available : collection_max;
 size_t first = 0;
 for(; first < limit; ++first) {
  yyjson_val *item = yyjson_arr_get(items, first);
  if(!yyjson_obj_get(item, "title")) {
   uint64_t track_id;
   if(item_id(item, &track_id)) break;
   continue;
  }
  trackref track;
  char isrc[13], link[permalink_max + 1U];
  if(!parse_track(item, &track, isrc, track_link(item, link), false, nullptr)) continue;
  if(!results_add_track(result, &track)) goto oom;
 }
 remaining = limit - first;
 size_t alloc_size;
 if(remaining && (ckd_mul(&alloc_size, remaining, sizeof(*entries)) || !(entries = calloc(1, alloc_size)))) goto oom;
 for(size_t i = 0; i < remaining; ++i) {
  yyjson_val *item = yyjson_arr_get(items, first + i);
  if(!yyjson_obj_get(item, "title")) (void)item_id(item, &entries[i].id);
  else if(!item_parse(&entries[i], item)) goto oom;
 }
 yyjson_doc_free(*document);
 *document = nullptr;
 for(size_t offset = 0; offset < remaining;) {
  sc_batch batches[6] = {};
  thrd_t threads[6UL - 1];
  size_t started = 0, count = 0;
  while(count < 6 && offset < remaining) {
   sc_batch *batch = &batches[count++];
   batch->begin = offset;
   batch->items = entries;
   batch->is_cancelled = is_cancelled;
   batch->cancel_context = cancel_context;
   for(; offset < remaining && batch->count < 50; ++offset)
    if(entries[offset].id) batch->ids[batch->count++] = entries[offset].id;
   batch->end = offset;
  }
  for(size_t i = 0; i < count; ++i) {
   if(!batches[i].count) continue;
   if(i + 1 == count || started == _Countof(threads) || thrd_create(&threads[started], fetch_batch, &batches[i]) != thrd_success) (void)fetch_batch(&batches[i]);
   else ++started;
  }
  for(size_t i = 0; i < started; ++i) thrd_join(threads[i], nullptr);
  for(size_t i = 0; i < count; ++i) {
   status = batches[i].status;
   if(status != result_ok) {
    if(error) *error = batches[i].error;
    goto fail;
   }
   status = append_batch(result, &batches[i], error);
   if(status != result_ok) goto fail;
  }
 }
 items_free(entries, remaining);
 results_set_partial(result, results_count(result) < available || results_count(result) < total);
 *out = result;
 return result_ok;
oom:
 status = error_oom(error);
fail:
 if(entries) items_free(entries, remaining);
 results_free(result);
 return status;
}
media_result sc_parse_html(HttpReply *body, strview permalink, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error) {
 yyjson_doc *document = json_parse(html_script_json(reply_text(body), "window.__sc_hydration = "));
 defer yyjson_doc_free(document);
 reply_free(body);
 yyjson_val *root = yyjson_doc_get_root(document);
 for(size_t i = 0; i < yyjson_arr_size(root); ++i) {
  yyjson_val *entry = yyjson_arr_get(root, i);
  yyjson_val *hydratable = yyjson_obj_get(entry, "hydratable");
  if(yyjson_equals_str(hydratable, "playlist")) return parse_collection(&document, yyjson_obj_get(entry, "data"), permalink, is_cancelled, cancel_context, out, error);
  if(!yyjson_equals_str(hydratable, "sound")) continue;
  trackref track;
  char isrc[13], normalized[permalink_max + 1U];
  yyjson_val *item = yyjson_obj_get(entry, "data");
  const strview uri = track_link(item, normalized);
  if(!uri.size || !text_equal(uri, permalink)) continue;
  bool denied = false;
  if(!parse_track(item, &track, isrc, uri, false, &denied))
   return denied ? error_access_denied(error, "soundcloud track is not publicly streamable") : error_bad_media(error, "invalid soundcloud response");
  results_builder *result = results_create(load_track);
  if(!results_add_track(result, &track)) {
   results_free(result);
   return error_oom(error);
  }
  *out = result;
  return result_ok;
 }
 return yyjson_arr_size(root) ? error_set(error, media_rejected, error_no_matches, "soundcloud track or playlist not found")
                              : error_bad_media(error, "soundcloud public metadata is missing");
}
