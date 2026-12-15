// SPDX-License-Identifier: Apache-2.0
#include "public-streams.h"
#include "../media/fetch/isrc.h"
#include "../media/fetch/labels.h"
media_result public_json(strview url, strview host, strview payload, cancel_check cancelled, void *context, fetch_session *session, yyjson_doc **doc, media_error_view *error) {
 const strview headers[] = {text_starts(url, "https://api.audius.co/") ? text_from("Accept: application/json") : text_from("Accept: */*"),
                            text_from("Content-Type: application/json")};
 const fetch_request req = {.url = url,
                            .allowed_host = host,
                            .user_agent = text_from("Mozilla/5.0"),
                            .body = payload,
                            .headers = headers,
                            .header_count = payload.size ? 2 : 1,
                            .response_limit = 4U * 1024U * 1024U,
                            .method = payload.size ? fetch_post : fetch_get,
                            .is_cancelled = cancelled,
                            .cancel_context = context,
                            .session = session};
 HttpReply *body = nullptr;
 long code = 0;
 const media_result status = sources_fetch(&req, &body, &code, error);
 if(status != result_ok) return status;
 if(code != 200) {
  reply_free(body);
  return error_set(error, media_rejected, error_network, "independent catalog request failed");
 }
 *doc = yyjson_read((const char *)reply_data(body), reply_size(body), 0);
 reply_free(body);
 return *doc ? result_ok : error_set(error, media_rejected, error_network, "invalid catalog json");
}
media_result public_add_valid(results_builder *builder, strview source, strview id, strview uri, strview title, strview author, int64_t duration, strview artwork, strview isrc) {
 char normalized[13];
 trackref track = {.seekable = true, .identifier = id, .source_name = source, .uri = uri, .title = title, .author = author, .length_ms = duration};
 if(text_starts(artwork, "https://") && label_valid(artwork, 8192)) {
  track.artwork_url = artwork;
  track.has_artwork_url = true;
 }
 if(catalog_isrc_normalize(isrc, normalized)) {
  track.isrc = (strview){normalized, 12};
  track.has_isrc = true;
 }
 return results_add_track(builder, &track) ? result_ok : result_oom;
}
media_result public_add_track(results_builder *builder, strview source, strview id, strview uri, strview title, strview author, int64_t duration, strview artwork, strview isrc) {
 if(!label_valid(title, 1024) || !label_valid(author, 1024) || duration <= 0) return result_ok;
 return public_add_valid(builder, source, id, uri, title, author, duration, artwork, isrc);
}
bool public_set_list(results_builder *builder, strview source, strview id, strview uri, strview title, strview author, strview artwork, uint32_t kind, uint64_t total) {
 collection_view collection = {.kind = kind,
                               .flags = collection_has_kind | collection_has_id | collection_has_uri | collection_total,
                               .identifier = id,
                               .uri = uri,
                               .source_name = source,
                               .total_tracks = total};
 if(label_valid(author, 1024)) {
  collection.author = author;
  collection.flags |= collection_has_author;
 }
 if(text_starts(artwork, "https://") && label_valid(artwork, 8192)) collection.artwork_url = artwork;
 return results_set_collection(builder, title, &collection);
}
media_result publish_mp3(strview source, strview url, media_sink sink, void *sink_context, media_error_view *error) {
 if(!url.size) return error_set(error, media_unsupported, error_no_source, "public stream unavailable");
 const ref_view media = {.flags = has_mime | media_has_codec, .url = url, .mime_type = text_from("audio/mpeg"), .codec = text_from("mp3"), .source_name = source};
 return sink(sink_context, &media) ? result_ok : result_oom;
}
