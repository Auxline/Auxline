// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../session/registry.h"
#include "../media/media.h"
#include <stdint.h>
bool deck_seekable(const plr *snapshot, int64_t position_ms);
seek_outcome deck_seek(const plr *snapshot, media_pipeline *pipeline, int64_t cur_pos_ms, int64_t wanted_pos_ms, bool rewind, media_error_view *error);
