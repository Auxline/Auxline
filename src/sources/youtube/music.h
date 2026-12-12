// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "sources.h"
#include <yyjson.h>
media_result yt_music_config(sources_host *host, char version[65], char country[3], media_error_view *error);
media_result yt_music_request(sources_host *host, const char *version, const char *country, const char *url, const char *key, strview value, const char *params, strview video_id,
                              yyjson_doc **out, media_error_view *error);
media_result yt_music_search(sources_host *host, strview query, media_error_view *error);
media_result yt_music_album(sources_host *host, strview id, media_error_view *error);
