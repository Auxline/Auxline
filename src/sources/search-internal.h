// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "search.h"
#include <threads.h>
static constexpr size_t token_bytes = 4096;
static constexpr size_t search_url_len = 2048;
typedef struct {
 mtx_t mutex;
 char value[token_bytes + 1U];
 size_t length;
 int64_t expires_ms;
} anonymous_token;
typedef struct {
 cancel_check is_cancelled;
 void *cancel_context;
} search_context;
media_result spotify_search(const search_context *context, strview query, results_builder **out, media_error_view *error);
size_t search_find(strview text, size_t from, const char *needle);
bool search_append(char *output, size_t capacity, size_t *length, const char *data, size_t size);
bool token_char(char c);
media_result search_get(const search_context *context, strview url, const char *host, const strview *headers, size_t header_count, bool large, HttpReply **body, long *code,
                        media_error_view *error);
bool token_copy(anonymous_token *token, bool refresh, char *output);
void token_store(anonymous_token *token, strview value, int64_t expires_ms, char *output);
results_builder *search_tracks(yyjson_val *items, bool (*parse)(results_builder *, yyjson_val *));
bool search_label(yyjson_val *value, strview *output);
void search_set_artwork(trackref *track, strview value, const char *prefix);
trackref track_base(const char *source, strview id, strview title, strview author, int64_t length);
media_result search_get_session(const search_context *context, fetch_session *session, strview url, const char *host, const strview *headers, size_t header_count, bool large,
                                HttpReply **body, long *code, media_error_view *error);
bool search_https_url(strview value, const char *prefix);
void search_set_isrc(trackref *track, yyjson_val *value, char isrc[13]);
media_result sc_client_id(const search_context *context, bool refresh, char *output, media_error_view *error);
bool sc_track(results_builder *builder, yyjson_val *item);
media_result search_apple_token(const search_context *context, bool refresh, char *output, media_error_view *error);
strview apple_artwork(yyjson_val *attributes, char buffer[static search_url_len]);
bool apple_track(results_builder *builder, yyjson_val *item);
