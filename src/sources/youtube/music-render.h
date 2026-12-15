// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "music.h"
bool yt_music_track(yyjson_val *node, trackref *track, char title[1024], char author[1024], char uri[64], strview album_author, strview album_artwork);
strview yt_music_authors(yyjson_val *runs, char output[1024]);
[[nodiscard]] yyjson_val *yt_music_sections(yyjson_val *content);
[[nodiscard]] yyjson_val *yt_selected_content(yyjson_val *tabs);
