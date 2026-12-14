// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../session/registry.h"
#include "../media/media.h"
bool deck_track_view(const plr *snapshot, trackref *view);
bool deck_track_range(trackref *track, const ref_view *reference, trackrange snapshot_range, trackrange *resolved_range);
