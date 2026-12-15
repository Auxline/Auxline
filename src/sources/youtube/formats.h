// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "shared.h"
size_t yt_audio_options(yyjson_val *root, trackopt options[32]);
media_result yt_select_audio(sources_host *host, yyjson_val *root, uint32_t attempt, strview requested, media_error_view *error);
media_result yt_cast_select(sources_host *host, yyjson_val *root, strview script, strview requested, media_error_view *error);
