// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "ascii.h"
#include "client.h"
#include "catalog-limits.h"
#include "../../media/fetch/labels.h"
#include "../public-streams.h"
#include <stdio.h>
static bool audius_id(strview id) {
 if(!id.size || id.size > 32) return false;
 for(size_t i = 0; i < id.size; ++i)
  if(!ascii_alnum((unsigned char)id.data[i])) return false;
 return true;
}
static bool audius_available(const yyjson_val *v) {
 return yyjson_is_true(yyjson_obj_get(v, "is_streamable")) && !yyjson_is_true(yyjson_obj_get(v, "is_stream_gated")) &&
        yyjson_is_true(yyjson_obj_get(yyjson_obj_get(v, "access"), "stream"));
}
static media_result audius_append(results_builder *builder, const yyjson_val *track) {
 const strview key = json_field(track, "id"), permalink = json_field(track, "permalink");
 const yyjson_val *duration = yyjson_obj_get(track, "duration");
 const int64_t seconds = yyjson_get_sint(duration);
 if(!yyjson_is_int(duration) || !audius_available(track) || !audius_id(key) || !text_starts(permalink, "/") || permalink.size > 1000 || seconds <= 0 || seconds > 8'640'000)
  return result_ok;
 char uri[1040];
 const int n = snprintf(uri, sizeof(uri), "https://audius.co%.*s", (int)permalink.size, permalink.data);
 if(n <= 0 || (size_t)n >= sizeof(uri)) return result_ok;
 return public_add_track(builder, text_from("audius"), key, text_from(uri), json_field(track, "title"), json_field(yyjson_obj_get(track, "user"), "name"), seconds * 1000,
                         json_field(yyjson_obj_get(track, "artwork"), "480x480"), json_field(track, "isrc"));
}
static bool audius_list_path(strview path) {
 const char *separator = memchr(path.data + 1, '/', path.size - 1);
 if(!separator) return false;
 strview tail = {separator, (size_t)(path.data + path.size - separator)};
 return text_starts(tail, "/playlist/") || text_starts(tail, "/album/");
}
static media_result audius_collection(yyjson_doc *metadata, cancel_check cancelled, void *context, fetch_session *session, results_builder **out, media_error_view *error) {
 defer yyjson_doc_free(metadata);
 const yyjson_val *playlist = yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(metadata), "data"), 0);
 const strview id = json_field(playlist, "id"), path = json_field(playlist, "permalink");
 results_builder *builder = results_create(load_playlist);
 if(!builder) return result_oom;
 if(!audius_id(id) || !text_starts(path, "/") || path.size > 1000 || yyjson_is_true(yyjson_obj_get(playlist, "is_private")) ||
    yyjson_is_true(yyjson_obj_get(playlist, "is_stream_gated"))) {
  *out = builder;
  return result_ok;
 }
 char uri[1040], url[256];
 const int n = snprintf(uri, sizeof(uri), "https://audius.co%.*s", (int)path.size, path.data);
 const int request_size = snprintf(url, sizeof(url), "https://api.audius.co/v1/playlists/%.*s/tracks?app_name=Auxline", (int)id.size, id.data);
 if(n <= 0 || (size_t)n >= sizeof(uri) || request_size <= 0 || (size_t)request_size >= sizeof(url)) {
  results_free(builder);
  return error_bad_media(error, "invalid audius response");
 }
 strview name = json_field(playlist, "playlist_name");
 strview author = json_field(yyjson_obj_get(playlist, "user"), "name");
 strview artwork = json_field(yyjson_obj_get(playlist, "artwork"), "480x480");
 const uint64_t reported = yyjson_get_uint(yyjson_obj_get(playlist, "track_count"));
 const uint32_t kind = yyjson_is_true(yyjson_obj_get(playlist, "is_album")) ? collection_album : collection_playlist;
 yyjson_doc *doc = nullptr;
 defer yyjson_doc_free(doc);
 media_result status = public_json(text_from(url), text_from("api.audius.co"), (strview){}, cancelled, context, session, &doc, error);
 if(status != result_ok) {
  results_free(builder);
  return status;
 }
 const yyjson_val *tracks = yyjson_obj_get(yyjson_doc_get_root(doc), "data");
 const size_t count = yyjson_arr_size(tracks);
 const uint64_t total = reported > count ? reported : count;
 for(size_t i = 0; status == result_ok && i < count && results_count(builder) < collection_max; ++i) status = audius_append(builder, yyjson_arr_get(tracks, i));
 if(status == result_ok && !public_set_list(builder, text_from("audius"), id, text_from(uri), name, author, artwork, kind, total)) status = result_oom;
 results_set_partial(builder, results_count(builder) < total);
 if(status == result_ok) *out = builder;
 else results_free(builder);
 return status;
}
media_result audius_load(strview id, bool search, cancel_check cancelled, void *context, results_builder **out, media_error_view *error) {
 *out = nullptr;
 if(text_take(&id, "ausearch:")) search = true;
 else (void)text_take(&id, "audius:");
 char url[2049], encoded[1537];
 size_t encoded_size = 0;
 int n;
 bool collection = false;
 if(search) {
  if(!label_valid(id, 512) || !url_append_encoded(encoded, sizeof(encoded), &encoded_size, id)) return error_bad_media(error, "invalid audius request");
  n = snprintf(url, sizeof(url),
               "https://api.audius.co/v1/tracks/"
               "search?query=%s&limit=%zu&app_name=Auxline",
               encoded, search_max);
 } else if(audius_id(id)) {
  n = snprintf(url, sizeof(url), "https://api.audius.co/v1/tracks/%.*s?app_name=Auxline", (int)id.size, id.data);
 } else {
  if(!text_starts_ci(id, "https://audius.co/")) return error_bad_media(error, "invalid audius request");
  strview path = {id.data + 17, id.size - 17};
  size_t length = 0;
  while(length < path.size && path.data[length] != '?' && path.data[length] != '#') ++length;
  path.size = length;
  if(path.size <= 1 || !url_append_encoded(encoded, sizeof(encoded), &encoded_size, path)) return error_bad_media(error, "invalid audius request");
  collection = audius_list_path(path);
  n = snprintf(url, sizeof(url), "https://api.audius.co/v1/%s?permalink=%s&app_name=Auxline", collection ? "playlists" : "tracks", encoded);
 }
 if(n <= 0 || (size_t)n >= sizeof(url)) return error_bad_media(error, "invalid audius request");
 fetch_session session = {};
 defer fetch_close(&session);
 yyjson_doc *doc = nullptr;
 media_result status = public_json(text_from(url), text_from("api.audius.co"), (strview){}, cancelled, context, collection ? &session : nullptr, &doc, error);
 if(status != result_ok) return status;
 const yyjson_val *data = yyjson_obj_get(yyjson_doc_get_root(doc), "data");
 if(collection) return audius_collection(doc, cancelled, context, &session, out, error);
 results_builder *builder = results_create(search ? load_search : load_track);
 if(!builder) status = result_oom;
 const bool array = yyjson_is_arr(data);
 size_t count = search ? yyjson_arr_size(data) : 1;
 for(size_t i = 0; status == result_ok && i < count && results_count(builder) < search_max; ++i) status = audius_append(builder, array ? yyjson_arr_get(data, i) : data);
 yyjson_doc_free(doc);
 if(status == result_ok) *out = builder;
 else results_free(builder);
 return status;
}
media_result audius_media(strview id, cancel_check cancelled, void *context, media_sink sink, void *sink_context, media_error_view *error) {
 yyjson_doc *doc = nullptr;
 strview url = {};
 char buffer[256];
 if(!audius_id(id)) return error_bad_media(error, "invalid audius response");
 int n = snprintf(buffer, sizeof(buffer), "https://api.audius.co/v1/tracks/%.*s?app_name=Auxline", (int)id.size, id.data);
 if(n <= 0 || (size_t)n >= sizeof(buffer)) return error_bad_media(error, "invalid audius response");
 media_result status = public_json(text_from(buffer), text_from("api.audius.co"), (strview){}, cancelled, context, nullptr, &doc, error);
 if(status != result_ok) return status;
 if(audius_available(yyjson_obj_get(yyjson_doc_get_root(doc), "data"))) {
  n = snprintf(buffer, sizeof(buffer), "https://api.audius.co/v1/tracks/%.*s/stream?app_name=Auxline", (int)id.size, id.data);
  if(n > 0 && (size_t)n < sizeof(buffer)) url = text_from(buffer);
 }
 status = publish_mp3(text_from("audius"), url, sink, sink_context, error);
 yyjson_doc_free(doc);
 return status;
}
