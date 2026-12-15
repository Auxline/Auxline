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
 char id_storage[32];
 char name_storage[1024];
 artist_queue top_tracks;
 artist_queue radio;
 bool has_top_tracks;
 bool has_radio;
} artist_info;
media_result yt_music_queue(sources_host *host, const char *version, const char *country, const artist_info *artist, bool radio, const artist_queue *endpoint,
                            media_error_view *error);
