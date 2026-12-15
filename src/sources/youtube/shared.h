// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../media/fetch/labels.h"
#include "internal/error.h"
#include "ascii.h"
#include "json.h"
#include "sources.h"
#include <string.h>
#include <yyjson.h>
static constexpr size_t continue_limit = 3;
static constexpr int64_t yt_max_ms = 8'640'000'000;
static inline int64_t yt_seconds_ms(strview v) {
 uint64_t n;
 return v.size <= 7 && ascii_uint(v.data, v.size, 10, yt_max_ms / 1000, &n) ? (int64_t)n * 1000 : 0;
}
static inline bool yt_https_url(strview url) {
 if(url.size < 9 || url.size > 8192 || memcmp(url.data, "https://", 8)) return false;
 for(size_t i = 0; i < url.size; ++i)
  if((unsigned char)url.data[i] <= 32 || (unsigned char)url.data[i] == 127 || url.data[i] == '\\') return false;
 return true;
}
media_result yt_add_unique(sources_host *host, const trackref *track, char seen[][11], size_t *count, media_error_view *error);
bool yt_video_renderer(yyjson_val *node, trackref *track, char title[1024], char author[1024], char uri[64]);
bool yt_lockup_renderer(yyjson_val *node, trackref *track, char author[1024], char uri[64]);
bool yt_video_id_ok(strview id);
bool yt_clock_tail(strview value, size_t offset, int64_t *seconds);
strview yt_render_text(yyjson_val *node, char buffer[1024]);
bool yt_endpoint_matches(yyjson_val *endpoint, strview id);
bool yt_identity_matches(yyjson_val *node, const char *key, strview id);
void yt_free_continues(strview seen[continue_limit]);
bool yt_id_chars(strview id, bool token);
bool yt_save_token(strview *slot, strview token);
bool yt_saved_token(const strview *seen, size_t count, strview token);
bool yt_find_renderer(yyjson_val *root, const char *key, size_t levels, yyjson_val **found);
bool yt_capture_token(strview candidate, strview *token);
bool yt_legacy_token(yyjson_val *list, strview *token);
bool yt_browse_client(yyjson_doc *config, const char *name, char version[65], char country[3]);
trackref yt_track(strview id, strview title, strview author, int64_t length, strview artwork, bool music, char uri[64]);
strview yt_thumbnail(yyjson_val *v);
strview yt_trim(strview value);
int64_t yt_render_duration(strview v);
bool yt_finite_renderer(yyjson_val *node);
