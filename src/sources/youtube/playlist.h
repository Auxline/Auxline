// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "sources.h"
media_result yt_playlist(sources_host *host, strview id, strview seed, bool has_position, int64_t position, media_error_view *error);
bool yt_playlist_id_ok(strview id);
bool yt_mix_id(strview id);
