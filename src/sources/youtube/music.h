// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "sources.h"
#include <yyjson.h>
media_result yt_music_search(sources_host *host, strview query, media_error_view *error);
media_result yt_music_album(sources_host *host, strview id, media_error_view *error);
bool yt_music_track(yyjson_val *node, trackref *track, char title[1024], char author[1024], char uri[64], strview album_author, strview album_artwork);
strview yt_music_authors(yyjson_val *runs, char output[1024]);
[[nodiscard]] yyjson_val *yt_music_sections(yyjson_val *content);
