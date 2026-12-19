// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "sources.h"
typedef struct artist_queue {
 strview playlist_id;
 strview params;
 strview video_id;
} artist_queue;
typedef struct artist_info {
 strview id;
 strview channel_id;
 strview name;
 strview artwork;
} artist_info;
media_result yt_music_queue(sources_host *host, const artist_info *artist, bool radio, const artist_queue *endpoint, media_error_view *error);
