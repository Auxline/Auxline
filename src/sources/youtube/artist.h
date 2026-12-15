// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "sources.h"
bool artist_id_valid(strview id);
bool yt_artist_id_norm(strview input, strview *normalized);
media_result yt_artist_load(sources_host *host, strview id, bool radio, media_error_view *error);
media_result yt_music_related(sources_host *host, strview seed, media_error_view *error);
