// SPDX-License-Identifier: Apache-2.0
#include <stddefer.h>
#include "catalog-limits.h"
#include "form.h"
#include "client.h"
#include "fields.h"
#include "internal/error.h"
#include "internal/source-url.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct deezer_resource {
 strview type;
 strview identifier;
} deezer_resource;
static void strip_locale_prefix(strview *path) {
 const char *text = path->data;
 if(path->size <= 3 || !ascii_alpha((unsigned char)text[0]) || !ascii_alpha((unsigned char)text[1])) return;
 const size_t length = text[2] == '/'                                                                                                                     ? 3
                       : path->size > 6 && text[2] == '-' && ascii_alpha((unsigned char)text[3]) && ascii_alpha((unsigned char)text[4]) && text[5] == '/' ? 6
                                                                                                                                                          : 0;
 *path = (strview){text + length, path->size - length};
}
static bool deezer_url_path(strview identifier, strview *path) {
 static const char *const hosts[] = {"www.deezer.com", "deezer.com"};
 if(srcurl_check_ref(identifier.data, identifier.size) != source_url_ok) return false;
 for(size_t index = 0; index < _Countof(hosts); ++index) {
  if(url_catalog_path(identifier.data, identifier.size, hosts[index], strlen(hosts[index]), path)) return true;
 }
 return false;
}
static bool parse_resource(strview identifier, deezer_resource *resource) {
 if(!identifier.size || identifier.size > ref_max_bytes || memchr(identifier.data, '\0', identifier.size)) return false;
 strview path = identifier;
 char separator = ':';
 if(!text_take(&path, "deezer:")) {
  if(!deezer_url_path(identifier, &path)) return false;
  const char *query = memchr(path.data, '?', path.size);
  if(query) path.size = (size_t)(query - path.data);
  strip_locale_prefix(&path);
  separator = '/';
 }
 strview type;
 strview id;
 if(!url_parts(path.data, path.size, separator, &type, &id)) return false;
 if(!(text_is(type, "track") || text_is(type, "album") || text_is(type, "playlist")) || !deezer_valid_id(id)) return false;
 *resource = (deezer_resource){.type = type, .identifier = id};
 return true;
}
static bool share_ok(strview identifier) {
 if(!text_take_ci(&identifier, "https://link.deezer.com/") || !text_take(&identifier, "s/") || !identifier.size || identifier.size > 128) return false;
 for(size_t i = 0; i < identifier.size; ++i) {
  const unsigned char c = (unsigned char)identifier.data[i];
  if(!ascii_alnum(c) && c != '-' && c != '_') return false;
 }
 return true;
}
static bool share_target(char *buffer, size_t length, strview *decoded) {
 strview query = {buffer, length};
 *decoded = query;
 if(!text_take_ci(&query, "https://link.deezer.com/?")) return length != 0;
 if(srcurl_check_ref(buffer, length) != source_url_ok || buffer[length - 1] == '&') return false;
 strview value = {};
 while(query.size) {
  strview field = text_split(&query, '&');
  const strview key = text_split(&field, '=');
  if(!key.size || !field.data || memchr(key.data, '%', key.size)) return false;
  if(!text_is(key, "dest")) continue;
  if(value.data) return false;
  value = field;
 }
 size_t used;
 if(!url_decode(value, buffer, length, &used, false, false) || !used) return false;
 *decoded = (strview){buffer, used};
 return true;
}
static media_result fetch_url(const char *url, size_t url_length, cancel_check is_cancelled, void *cancel_context, fetch_session *session, char *location, size_t location_cap,
                              HttpReply **body, media_error_view *error) {
 const bool share = location != nullptr;
 const fetch_request request = {
 .url = {url, url_length},
 .allowed_host = share ? (strview){"link.deezer.com", sizeof("link.deezer.com") - 1U} : (strview){"api.deezer.com", sizeof("api.deezer.com") - 1U},
 .response_limit = share ? 64U * 1024U : 1024u * 1024u,
 .timeout_ms = 10000,
 .connect_timeout_ms = 5000,
 .is_cancelled = is_cancelled,
 .cancel_context = cancel_context,
 .session = session,
 .redirect_location = location,
 .redirect_capacity = location_cap,
 };
 long http_status = 0;
 const media_result status = sources_fetch(&request, body, &http_status, error);
 if(status == result_ok && (share ? http_status == 301 || http_status == 302 : http_status == 200 && *body)) return result_ok;
 reply_free(*body);
 *body = nullptr;
 if(status != result_ok) return status;
 if(http_status == 401 || http_status == 403) return error_set(error, media_rejected, access_err, "deezer rejected the catalog request");
 if(http_status == 404 || http_status == 410) return error_set(error, media_rejected, error_no_matches, "deezer resource was not found");
 if(http_status == 408 || http_status == 504) return error_set(error, result_timeout, error_timeout, "deezer catalog request timed out");
 if(http_status == 429 || http_status >= 500) return error_set(error, op_failed, error_network, "deezer catalog request failed");
 if(share) return error_bad_media(error, "deezer returned an invalid share link destination");
 if(http_status >= 300 && http_status < 400) return error_set(error, op_failed, error_network, "deezer returned an unexpected redirect");
 if(http_status >= 400) return error_set(error, media_rejected, bad_media_err, "deezer rejected the catalog request");
 return error_set(error, media_rejected, bad_media_err, "deezer returned an unexpected response");
}
static media_result fetch(const char *url, size_t url_length, cancel_check is_cancelled, void *cancel_context, fetch_session *session, HttpReply **body, media_error_view *error) {
 return fetch_url(url, url_length, is_cancelled, cancel_context, session, nullptr, 0, body, error);
}
static media_result resolve_share_link(strview identifier, cancel_check is_cancelled, void *cancel_context, char *destination, size_t capacity, deezer_resource *resource,
                                       media_error_view *error) {
 HttpReply *body = nullptr;
 const media_result status = fetch_url(identifier.data, identifier.size, is_cancelled, cancel_context, nullptr, destination, capacity, &body, error);
 reply_free(body);
 if(status != result_ok) return status;
 strview canonical;
 if(!share_target(destination, strlen(destination), &canonical) || !text_starts_ci(canonical, "https://"))
  return error_bad_media(error, "deezer returned an invalid share link destination");
 if(parse_resource(canonical, resource)) return result_ok;
 strview path;
 if(deezer_url_path(canonical, &path) && text_is(path, "deezer-links-404")) return error_set(error, media_rejected, error_no_matches, "deezer share link was not found");
 return error_bad_media(error, "deezer returned an invalid share link destination");
}
static media_result append_pages(cancel_check is_cancelled, void *cancel_context, fetch_session *session, const char *base_url, deezer_result *result, media_error_view *error) {
 for(uint32_t page_number = 0; page_number < 3 && result->more && result->offset < collection_max; ++page_number) {
  const size_t offset = result->offset;
  char url[256];
  const size_t remaining = collection_max - offset;
  const int written = snprintf(url, sizeof(url), "%s/tracks?index=%zu&limit=%zu", base_url, offset, remaining);
  if(written <= 0 || (size_t)written >= sizeof(url)) return error_set(error, internal_error, error_internal, "deezer collection page url construction failed");
  HttpReply *body = nullptr;
  media_result status = fetch(url, (size_t)written, is_cancelled, cancel_context, session, &body, error);
  if(status != result_ok) return status;
  defer reply_free(body);
  const strview json = reply_text(body);
  if(!json.size) return error_bad_media(error, "deezer returned an empty collection page");
  status = deezer_list_page(json, result, error);
  if(status != result_ok) return status;
  if(result->offset == offset) break;
 }
 return result_ok;
}
media_result deezer_client_load(strview identifier, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error) {
 *out = nullptr;
 if(!identifier.size) return error_set(error, result_bad_arg, bad_media_err, "invalid deezer request");
 deezer_resource resource;
 char destination[ref_max_bytes + 1U];
 if(share_ok(identifier)) {
  const media_result status = resolve_share_link(identifier, is_cancelled, cancel_context, destination, sizeof(destination), &resource, error);
  if(status != result_ok) return status;
 } else if(!parse_resource(identifier, &resource)) {
  return error_set(error, media_unsupported, error_no_source, "unsupported deezer resource");
 }
 char base_url[128];
 const int base_length =
 snprintf(base_url, sizeof(base_url), "https://api.deezer.com/%.*s/%.*s", (int)resource.type.size, resource.type.data, (int)resource.identifier.size, resource.identifier.data);
 if(base_length <= 0 || (size_t)base_length >= sizeof(base_url)) return error_set(error, internal_error, error_internal, "deezer resource url construction failed");
 fetch_session session = {};
 const bool track = text_is(resource.type, "track");
 fetch_session *session_ptr = track ? nullptr : &session;
 defer fetch_close(&session);
 HttpReply *body = nullptr;
 media_result status = fetch(base_url, (size_t)base_length, is_cancelled, cancel_context, session_ptr, &body, error);
 if(status != result_ok) return status;
 const strview json = reply_text(body);
 if(!json.size) {
  reply_free(body);
  return error_bad_media(error, track ? "Deezer returned an empty track response" : "Deezer returned an empty collection response");
 }
 if(track) {
  defer reply_free(body);
  return deezer_track_results(json, resource.identifier, out, error);
 }
 deezer_result result = {};
 status = deezer_parse_list(json, resource.type, resource.identifier, &result, error);
 reply_free(body);
 if(status == result_ok) status = append_pages(is_cancelled, cancel_context, session_ptr, base_url, &result, error);
 free(result.artwork);
 if(status != result_ok) return results_finish(out, result.builder, status);
 const size_t count = results_count(result.builder);
 results_set_partial(result.builder, result.more || count < result.offset || result.total_tracks > count);
 return results_finish(out, result.builder, result_ok);
}
media_result deezer_client_search(strview query, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error) {
 char url[1024];
 const int prefix_length = snprintf(url, sizeof(url), "https://api.deezer.com/search?limit=%zu&q=", search_max);
 size_t length = (size_t)prefix_length;
 *out = nullptr;
 if(!source_id_valid(query.data, query.size)) return error_set(error, result_bad_arg, bad_media_err, "invalid deezer request");
 if(prefix_length <= 0 || length >= sizeof(url) || !url_append_encoded(url, sizeof(url), &length, query)) {
  return error_set(error, result_bad_arg, bad_media_err, "deezer search query is too long");
 }
 HttpReply *body = nullptr;
 media_result status = fetch(url, length, is_cancelled, cancel_context, nullptr, &body, error);
 if(status != result_ok) return status;
 defer reply_free(body);
 const strview json = reply_text(body);
 return json.size ? deezer_search_results(json, out, error) : error_bad_media(error, "Deezer returned an empty search response");
}
