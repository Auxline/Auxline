// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "clock.h"
#include "catalog-limits.h"
#include "search-internal.h"
#include "../media/fetch/isrc.h"
#include "../media/fetch/labels.h"
#include "json.h"
#include "internal/error.h"
#include <stdckdint.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
#include <time.h>
size_t search_find(strview text, size_t from, const char *needle) {
 if(from > text.size) return SIZE_MAX;
 const char *match = memmem(text.data + from, text.size - from, needle, strlen(needle));
 return !match ? SIZE_MAX : (size_t)(match - text.data);
}
bool search_append(char *output, size_t capacity, size_t *length, const char *data, size_t size) {
 size_t end;
 if(ckd_add(&end, *length, size) || end >= capacity) return false;
 memcpy(output + *length, data, size);
 *length = end;
 output[end] = '\0';
 return true;
}
bool token_char(char c) { return ascii_alnum((unsigned char)c) || c == '-' || c == '_'; }
media_result search_get_session(const search_context *context, fetch_session *session, strview url, const char *host, const strview *headers, size_t header_count, bool large,
                                HttpReply **body, long *code, media_error_view *error) {
 const fetch_request request = {.url = url,
                                .allowed_host = text_from(host),
                                .user_agent = text_from(browser_user_agent),
                                .headers = headers,
                                .header_count = header_count,
                                .response_limit = (large ? 8 : 4) * 1024U * 1024U,
                                .is_cancelled = context->is_cancelled,
                                .cancel_context = context->cancel_context,
                                .session = session};
 *body = nullptr;
 *code = 0;
 return sources_fetch(&request, body, code, error);
}
media_result search_get(const search_context *context, strview url, const char *host, const strview *headers, size_t header_count, bool large, HttpReply **body, long *code,
                        media_error_view *error) {
 return search_get_session(context, nullptr, url, host, headers, header_count, large, body, code, error);
}
bool token_copy(anonymous_token *token, bool refresh, char *output) {
 if(!token->length || (refresh && !strcmp(token->value, output)) || (token->expires_ms && token->expires_ms - INT64_C(60000) <= wall_ms())) return false;
 memcpy(output, token->value, token->length + 1U);
 return true;
}
void token_store(anonymous_token *token, strview value, int64_t expires_ms, char *output) {
 text_copyz(token->value, value);
 token->length = value.size;
 token->expires_ms = expires_ms;
 memcpy(output, token->value, value.size + 1U);
}
bool search_label(yyjson_val *value, strview *output) { return json_string_view(value, output) && label_valid(*output, 1024); }
bool search_https_url(strview value, const char *prefix) {
 const size_t length = strlen(prefix);
 if(value.size <= length || value.size > search_url_len || memcmp(value.data, prefix, length)) return false;
 for(size_t index = 0; index < value.size; ++index)
  if((unsigned char)value.data[index] <= 32 || value.data[index] == 127 || value.data[index] == '\\') return false;
 return true;
}
void search_set_isrc(trackref *track, yyjson_val *value, char isrc[13]) {
 strview text;
 if(json_string_view(value, &text) && catalog_isrc_normalize(text, isrc)) {
  track->isrc = (strview){isrc, 12};
  track->has_isrc = true;
 }
}
void search_set_artwork(trackref *track, strview value, const char *prefix) {
 if(search_https_url(value, prefix)) {
  track->artwork_url = value;
  track->has_artwork_url = true;
 }
}
trackref track_base(const char *source, strview id, strview title, strview author, int64_t length) {
 return (trackref){.seekable = true, .identifier = id, .source_name = text_from(source), .title = title, .author = author, .length_ms = length};
}
typedef struct {
 const char *name;
 const char *host;
 const char *url_prefix;
 const char *url_suffix;
 const char *path[3];
 media_result (*token)(const search_context *, bool, char *, media_error_view *);
 bool header_token;
 bool (*parse)(results_builder *, yyjson_val *);
} provider;
static const provider providers[] = {
{"soundcloud", "api-v2.soundcloud.com", "https://api-v2.soundcloud.com/search/tracks?q=", "&client_id=", {"collection", nullptr, nullptr}, sc_client_id, false, sc_track},
{"applemusic",
 "amp-api.music.apple.com",
 "https://amp-api.music.apple.com/v1/catalog/us/search?types=songs&term=",
 "",
 {"results", "songs", "data"},
 search_apple_token,
 true,
 apple_track},
};
media_result provider_search(strview source, strview query, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error) {
 *out = nullptr;
 const provider *p = nullptr;
 for(size_t index = 0; index < _Countof(providers); ++index)
  if(text_is(source, providers[index].name)) p = &providers[index];
 const bool spotify = text_is(source, "spotify");
 if((!p && !spotify) || !query.size || query.size > 512) return error_bad_media(error, "invalid provider search");
 bool nonblank = false;
 for(size_t index = 0; index < query.size; ++index) nonblank = nonblank || query.data[index] != ' ';
 if(!nonblank) return error_bad_media(error, "invalid provider search");
 const search_context context = {is_cancelled, cancel_context};
 if(spotify) return spotify_search(&context, query, out, error);
 char token[token_bytes + 1U];
 HttpReply *body = nullptr;
 long code = 0;
 media_result status = result_ok;
 for(int attempt = 0; attempt < 2; ++attempt) {
  reply_free(body);
  status = p->token(&context, attempt != 0, token, error);
  if(status != result_ok) return status;
  char url[search_url_len];
  size_t url_length = 0;
  char header[token_bytes + 32U];
  size_t header_length = 0;
  char limit[24];
  const int limit_length = snprintf(limit, sizeof(limit), "&limit=%zu", search_max);
  if(!search_append(url, sizeof(url), &url_length, p->url_prefix, strlen(p->url_prefix)) || !url_append_encoded(url, sizeof(url), &url_length, query) || limit_length <= 0 ||
     (size_t)limit_length >= sizeof(limit) || !search_append(url, sizeof(url), &url_length, limit, (size_t)limit_length) ||
     (!p->header_token &&
      (!search_append(url, sizeof(url), &url_length, p->url_suffix, strlen(p->url_suffix)) || !search_append(url, sizeof(url), &url_length, token, strlen(token)))) ||
     !search_append(header, sizeof(header), &header_length, "Authorization: Bearer ", 22) || !search_append(header, sizeof(header), &header_length, token, strlen(token)))
   return error_bad_media(error, "provider search query is too long");
  const strview headers[] = {{header, header_length}, text_from("Origin: https://music.apple.com")};
  status = search_get(&context, (strview){url, url_length}, p->host, p->header_token ? headers : nullptr, p->header_token ? 2 : 0, false, &body, &code, error);
  if(status != result_ok || (code != 401 && code != 403)) break;
 }
 if(status == result_ok && code != 200) status = error_set(error, media_rejected, error_network, "provider search request failed");
 yyjson_doc *document = nullptr;
 yyjson_val *items = nullptr;
 if(status == result_ok) {
  document = json_parse(reply_text(body));
  items = yyjson_doc_get_root(document);
  for(size_t index = 0; index < 3 && p->path[index]; ++index) items = yyjson_obj_get(items, p->path[index]);
  if(!document) status = error_bad_media(error, "invalid provider search response");
 }
 results_builder *builder = nullptr;
 if(status == result_ok) {
  builder = results_create(load_search);
  for(size_t index = 0; builder && index < yyjson_arr_size(items) && index < search_max; ++index)
   if(!p->parse(builder, yyjson_arr_get(items, index))) {
    results_free(builder);
    builder = nullptr;
   }
  if(!builder) status = error_oom(error);
 }
 yyjson_doc_free(document);
 reply_free(body);
 *out = builder;
 return status;
}
