// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "lyrics-format.h"
#include "../ws/server.h"
typedef struct lyricstate lyricstate;
[[nodiscard]] lyricstate *lyrics_create(void);
void lyrics_stop(lyricstate *runtime);
void lyrics_free(lyricstate *runtime);
uint64_t lyrics_submit(lyricstate *runtime, const trackref *track);
uint64_t lyrics_take(lyricstate *runtime, lyrics_data *out);
void lyrics_load(lyricstate *runtime, strview query, ws_reply *response);
