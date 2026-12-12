// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "sources.h"
#include <yyjson.h>
media_result yt_player_request(sources_host *host, strview id, yyjson_doc **out, media_error_view *error);
typedef enum youtube_client : uint8_t { youtube_visionos, youtube_tv, youtube_cast } youtube_client;
media_result yt_tv_media(sources_host *host, strview id, youtube_client client, strview rendition, media_error_view *error);
media_result yt_cast_resolve(sources_host *host, strview form, strview direct, strview script, yyjson_doc **resolved, media_error_view *error);
