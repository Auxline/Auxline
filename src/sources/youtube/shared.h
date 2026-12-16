// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../media/fetch/labels.h"
#include "internal/error.h"
#include "internal/source-url.h"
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
static inline bool yt_https_url(strview url) { return url.size >= 9 && url.size <= 8192 && text_starts(url, "https://") && url_text_ok(url, true); }
static inline void yt_save_label(strview *label, char *buffer) {
 if(label->size && label->data != buffer) {
  memcpy(buffer, label->data, label->size);
  label->data = buffer;
 }
}
media_result yt_add_unique(sources_host *host, const trackref *track, char seen[][11], size_t *count, media_error_view *error);
[[nodiscard]] yyjson_val *yt_selected_content(yyjson_val *tabs, bool strict);
bool yt_video_renderer(yyjson_val *node, trackref *track, char title[1024], char author[1024], char uri[64]);
bool yt_lockup_renderer(yyjson_val *node, trackref *track, char author[1024], char uri[64]);
bool yt_video_id_ok(strview id);
bool yt_clock_tail(strview value, size_t offset, int64_t *seconds);
strview yt_render_text(yyjson_val *node, char buffer[1024]);
void yt_free_continues(strview seen[continue_limit]);
bool yt_id_chars(strview id, bool token);
bool yt_save_token(strview *slot, strview token);
bool yt_saved_token(const strview *seen, size_t count, strview token);
bool yt_find_renderer(yyjson_val *root, const char *key, size_t levels, yyjson_val **found);
bool yt_capture_token(strview candidate, strview *token);
typedef enum { token_playlist, token_album, token_radio } yt_token_kind;
bool yt_list_token(yyjson_val *list, strview *token, yt_token_kind kind);
strview yt_bullet(strview *rest);
bool yt_browse_client(yyjson_doc *config, const char *name, char version[65], char country[3]);
trackref yt_track(strview id, strview title, strview author, int64_t length, strview artwork, bool music, char uri[64]);
strview yt_thumbnail(yyjson_val *v);
strview yt_trim(strview value);
int64_t yt_render_duration(strview v);
bool yt_finite_renderer(yyjson_val *node);
bool artist_id_valid(strview id);
bool yt_artist_id_norm(strview input, strview *normalized);
media_result yt_artist_load(sources_host *host, strview id, bool radio, media_error_view *error);
media_result yt_music_related(sources_host *host, strview seed, media_error_view *error);
size_t yt_audio_options(yyjson_val *root, trackopt options[32]);
media_result yt_select_audio(sources_host *host, yyjson_val *root, uint32_t attempt, strview requested, media_error_view *error);
media_result yt_cast_select(sources_host *host, yyjson_val *root, strview script, strview requested, media_error_view *error);
media_result yt_playlist(sources_host *host, strview id, strview seed, bool has_position, int64_t position, media_error_view *error);
bool yt_playlist_id_ok(strview id);
bool yt_mix_id(strview id);
[[nodiscard]] yyjson_doc *yt_extract_page(sources_host *host, strview page, const char *marker);
media_result yt_search(sources_host *host, strview query, media_error_view *error);
