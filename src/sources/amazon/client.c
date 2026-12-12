// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "../metadata.h"
#include "catalog-limits.h"
#include "client.h"
#include "resource.h"
#include "../public-streams.h"
#include "../json.h"
#include "../../media/fetch/labels.h"
#include "internal/error.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>
const char *const amazon_domains[13] = {"music.amazon.com",
                                        "music.amazon.com.br",
                                        "music.amazon.co.uk",
                                        "music.amazon.de",
                                        "music.amazon.fr",
                                        "music.amazon.it",
                                        "music.amazon.es",
                                        "music.amazon.co.jp",
                                        "music.amazon.in",
                                        "music.amazon.com.mx",
                                        "music.amazon.ca",
                                        "music.amazon.com.au",
                                        nullptr};
bool amazon_host_matches(strview host) {
 for(const char *const *domain = amazon_domains; *domain; ++domain)
  if(text_is(host, *domain)) return true;
 return false;
}
bool amazon_valid_id(strview id, bool community) {
 if(community ? id.size < 32 || id.size > 80 : id.size != 10) return false;
 for(size_t i = 0; i < id.size; ++i) {
  const unsigned char c = (unsigned char)id.data[i];
  if(!((c >= 'A' && c <= 'Z') || (ascii_digit(c)) || (community && c >= 'a' && c <= 'z'))) return false;
 }
 return true;
}
static const char *kind_path(amazon_kind kind) {
 switch(kind) {
 case amazon_track: return "tracks";
 case amazon_album: return "albums";
 case amazon_playlist: return "playlists";
 case amazon_user_list: return "user-playlists";
 }
 return "";
}
bool amazon_parse(strview input, amazon_resource *r) {
 if(!input.data || !text_starts(input, "https://") || input.size > 4096 || memchr(input.data, 0, input.size)) return false;
 const char *host = input.data + 8;
 const char *end = input.data + input.size;
 const char *slash = memchr(host, '/', (size_t)(end - host));
 if(!slash) return false;
 r->host = (strview){host, (size_t)(slash - host)};
 if(!amazon_host_matches(r->host)) return false;
 strview path = {slash + 1, (size_t)(end - slash - 1)};
 const char *sep = memchr(path.data, '/', path.size);
 if(!sep) return false;
 strview kind = {path.data, (size_t)(sep - path.data)};
 if(text_is(kind, "tracks")) r->kind = amazon_track;
 else if(text_is(kind, "albums")) r->kind = amazon_album;
 else if(text_is(kind, "playlists")) r->kind = amazon_playlist;
 else if(text_is(kind, "user-playlists")) r->kind = amazon_user_list;
 else return false;
 const char *id = sep + 1, *p = id;
 while(p < end && *p != '/' && *p != '?' && *p != '#') ++p;
 r->id = (strview){id, (size_t)(p - id)};
 if(!amazon_valid_id(r->id, r->kind == amazon_user_list)) return false;
 strview selected = {};
 if(p < end && *p == '/') {
  ++p;
  const char *part = p;
  while(p < end && *p != '?' && *p != '#') ++p;
  if(p != part) {
   selected = (strview){part, (size_t)(p - part)};
   if(r->kind != amazon_album || !amazon_valid_id(selected, false)) return false;
  }
 }
 if(p < end && *p == '?') {
  ++p;
  while(p < end && *p != '#') {
   const char *field = p;
   while(p < end && *p != '&' && *p != '#') ++p;
   strview value = {field, (size_t)(p - field)};
   if(text_starts(value, "trackAsin=")) {
    strview track = {value.data + 10, value.size - 10};
    if(r->kind != amazon_album || !amazon_valid_id(track, false) || selected.size) return false;
    selected = track;
   }
   if(p < end && *p == '&') ++p;
  }
 }
 if(selected.size) {
  r->id = selected;
  r->kind = amazon_track;
 }
 return true;
}
bool amazon_make_url(char *buffer, size_t capacity, const amazon_resource *r, strview *out) {
 int n = snprintf(buffer, capacity, "https://%.*s/%s/%.*s", (int)r->host.size, r->host.data, kind_path(r->kind), (int)r->id.size, r->id.data);
 if(n <= 0 || (size_t)n >= capacity) return false;
 *out = (strview){buffer, (size_t)n};
 return true;
}
strview amazon_artwork(strview value) { return text_starts(value, "https://m.media-amazon.com/images/") && label_valid(value, 8192) ? value : (strview){}; }
media_result amazon_append(results_builder *builder, const amazon_resource *r, strview title, strview author, int64_t length, strview image, strview isrc) {
 if(!label_valid(title, 1024) || !label_valid(author, 1024) || length <= 0) return result_ok;
 char url[256];
 strview uri;
 if(!amazon_make_url(url, sizeof(url), r, &uri)) return result_bad_arg;
 return public_add_valid(builder, (strview){"amazonmusic", 11}, r->id, uri, title, author, length, image, isrc);
}
media_result amazon_load(strview identifier, cancel_check cancelled, void *context, results_builder **out, media_error_view *error) {
 *out = nullptr;
 amazon_resource r;
 if(!amazon_parse(identifier, &r)) return error_set(error, media_unsupported, error_no_source, "unsupported amazon music resource");
 char url[256], location[1024], relative[1024], redirected[256];
 strview target;
 fetch_session session = {};
 for(unsigned attempt = 0; attempt < 3; ++attempt) {
  if(!amazon_make_url(url, sizeof(url), &r, &target)) break;
  fetch_request request = {.url = target,
                           .allowed_host = r.host,
                           .user_agent = {"Googlebot", 9},
                           .response_limit = 4U * 1024U * 1024U,
                           .is_cancelled = cancelled,
                           .cancel_context = context,
                           .redirect_location = location,
                           .redirect_capacity = sizeof(location),
                           .session = &session};
  HttpReply *body = nullptr;
  long code = 0;
  media_result status = sources_fetch(&request, &body, &code, error);
  if(status != result_ok || code == 200) {
   fetch_close(&session);
   if(status == result_ok) status = amazon_parse_page(reply_text(body), &r, out, error);
   reply_free(body);
   return status;
  }
  reply_free(body);
  amazon_resource next;
  strview dest = text_from(location);
  if(code < 300 || code >= 400 || !dest.size) break;
  if(text_starts(dest, "/")) {
   int n = snprintf(relative, sizeof(relative), "https://%.*s%.*s", (int)r.host.size, r.host.data, (int)dest.size, dest.data);
   if(n <= 0 || (size_t)n >= sizeof(relative)) break;
   dest = (strview){relative, (size_t)n};
  }
  if(!amazon_parse(dest, &next) || next.kind != r.kind || !text_equal(next.host, r.host)) break;
  char stable[256];
  strview normalized;
  if(!amazon_make_url(stable, sizeof(stable), &next, &normalized) || text_equal(normalized, target)) break;
  memcpy(redirected, stable, normalized.size + 1);
  if(!amazon_parse(text_from(redirected), &r)) break;
 }
 fetch_close(&session);
 return error_set(error, media_unsupported, error_no_matches, "amazon music public resource is unavailable");
}
static media_result search_request(const fetch_request *request, yyjson_doc **out, media_error_view *error) {
 HttpReply *body = nullptr;
 long code = 0;
 media_result status = sources_fetch(request, &body, &code, error);
 *out = nullptr;
 if(status == result_ok && code == 200) *out = json_parse(reply_text(body));
 reply_free(body);
 if(status != result_ok) return status;
 return *out ? result_ok : error_set(error, media_rejected, error_network, "amazon music search request failed");
}
static media_result search_tracks(yyjson_val *root, results_builder **out, media_error_view *error) {
 yyjson_val *results = yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(root, "data"), "specificationSearch"), "result");
 if(!yyjson_is_arr(results) || yyjson_arr_size(yyjson_obj_get(root, "errors"))) return error_set(error, media_rejected, error_network, "amazon music search response failed");
 results_builder *builder = results_create(load_search);
 if(!builder) return result_oom;
 for(size_t i = 0; i < yyjson_arr_size(results) && results_count(builder) < search_max; ++i) {
  yyjson_val *edges = yyjson_obj_get(yyjson_arr_get(results, i), "edges");
  for(size_t j = 0; j < yyjson_arr_size(edges) && results_count(builder) < search_max; ++j) {
   yyjson_val *node = yyjson_obj_get(yyjson_arr_get(edges, j), "node");
   const strview id = json_field(node, "id");
   int64_t seconds;
   if(!amazon_valid_id(id, false) || !json_integer(yyjson_obj_get(node, "duration"), 1, 8'640'000, &seconds)) continue;
   yyjson_val *artists = yyjson_obj_get(yyjson_obj_get(node, "contributingArtists"), "edges");
   char names[1024];
   size_t used = 0;
   for(size_t k = 0; k < yyjson_arr_size(artists); ++k) {
    yyjson_val *edge = yyjson_arr_get(artists, k);
    if(!text_is(json_field(edge, "role"), "PRIMARY")) continue;
    const strview name = json_field(yyjson_obj_get(edge, "node"), "name");
    if(label_valid(name, sizeof(names))) (void)artist_append(names, sizeof(names), &used, name);
   }
   strview image = {};
   int64_t best = 0;
   yyjson_val *images = yyjson_obj_get(node, "images");
   for(size_t k = 0; k < yyjson_arr_size(images); ++k) {
    yyjson_val *item = yyjson_arr_get(images, k);
    int64_t width;
    const strview url = amazon_artwork(json_field(item, "url"));
    if(url.size && json_integer(yyjson_obj_get(item, "width"), 1, INT64_MAX, &width) && width > best) {
     best = width;
     image = url;
    }
   }
   const amazon_resource track = {.host = text_from("music.amazon.com"), .id = id, .kind = amazon_track};
   media_result status = amazon_append(builder, &track, json_field(node, "title"), (strview){names, used}, seconds * 1000, image, json_field(node, "isrc"));
   if(status != result_ok) {
    results_free(builder);
    return status;
   }
  }
 }
 *out = builder;
 return result_ok;
}
media_result amazon_search(strview query, cancel_check cancelled, void *context, results_builder **out, media_error_view *error) {
 *out = nullptr;
 if(!label_valid(query, 512)) return error_bad_media(error, "invalid amazon music request");
 fetch_request request = {.url = text_from("https://music.amazon.com/config.json?clientApplication=hornet"),
                          .allowed_host = text_from("music.amazon.com"),
                          .user_agent = text_from(browser_user_agent),
                          .response_limit = 256U * 1024U,
                          .is_cancelled = cancelled,
                          .cancel_context = context};
 yyjson_doc *config = nullptr;
 media_result status = search_request(&request, &config, error);
 if(status != result_ok) return status;
 yyjson_val *root = yyjson_doc_get_root(config);
 const char *const fields[][2] = {
 {"deviceId", "x-amzn-device-id"}, {"deviceType", "x-amzn-device-type"}, {"sessionId", "x-amzn-session-id"}, {"musicTerritory", "music-territory"}};
 char values[_Countof(fields)][256];
 strview headers[3U + _Countof(fields)] = {text_from("Content-Type: application/json"), text_from("Accept: application/graphql-response+json, application/json"),
                                           text_from("x-api-key: amzn1.application.0358fbc02a0f449698f433a15e1f8712")};
 for(size_t i = 0; i < _Countof(fields); ++i) {
  const strview value = json_field(root, fields[i][0]);
  if(!value.size || value.size > 200) {
   yyjson_doc_free(config);
   return error_set(error, media_rejected, error_network, "amazon music session metadata is missing");
  }
  int n = snprintf(values[i], sizeof(values[i]), "%s: %.*s", fields[i][1], (int)value.size, value.data);
  if(n <= 0 || (size_t)n >= sizeof(values[i])) {
   yyjson_doc_free(config);
   return result_bad_arg;
  }
  headers[i + 3U] = (strview){values[i], (size_t)n};
 }
 yyjson_doc_free(config);
 char operation[512];
 const int op_length = snprintf(operation, sizeof(operation),
                                "query SpecSearchSongResults($q:String!){specificationSearch(specificationSearchInput:"
                                "{searchText:$q,specifications:[{label:\"TopResults\",types:[\"track\"],limit:%zu}]})"
                                "{result{edges{node{... on Track{id title duration isrc images{url width} contributingArtists{edges{role "
                                "node{name}}}}}}}}}",
                                search_max);
 if(op_length <= 0 || (size_t)op_length >= sizeof(operation)) return result_bad_arg;
 yyjson_mut_doc *payload = yyjson_mut_doc_new(nullptr);
 if(!payload) return result_oom;
 yyjson_mut_val *object = yyjson_mut_obj(payload);
 yyjson_mut_val *variables = yyjson_mut_obj(payload);
 char *json = nullptr;
 size_t length = 0;
 if(object && variables && yyjson_mut_obj_add_str(payload, object, "query", operation) && yyjson_mut_obj_add_strn(payload, variables, "q", query.data, query.size) &&
    yyjson_mut_obj_add_val(payload, object, "variables", variables)) {
  yyjson_mut_doc_set_root(payload, object);
  json = yyjson_mut_write(payload, 0, &length);
 }
 yyjson_mut_doc_free(payload);
 if(!json) return result_oom;
 request.url = text_from("https://gql.music.amazon.com/");
 request.allowed_host = text_from("gql.music.amazon.com");
 request.headers = headers;
 request.header_count = _Countof(headers);
 request.body = (strview){json, length};
 request.method = fetch_post;
 yyjson_doc *result = nullptr;
 status = search_request(&request, &result, error);
 free(json);
 if(status == result_ok) status = search_tracks(yyjson_doc_get_root(result), out, error);
 yyjson_doc_free(result);
 return status;
}
