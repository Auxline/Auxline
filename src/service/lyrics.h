// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "lyrics-format.h"
#include "../ws/server.h"
typedef struct LyricsRuntime LyricsRuntime;
[[nodiscard]] LyricsRuntime *lyrics_create(void);
void lyrics_stop(LyricsRuntime *runtime);
void lyrics_free(LyricsRuntime *runtime);
uint64_t lyrics_submit(LyricsRuntime *runtime, const trackref *track);
uint64_t lyrics_take(LyricsRuntime *runtime, lyrics_data *out);
void lyrics_load(LyricsRuntime *runtime, strview query, ws_reply *response);
