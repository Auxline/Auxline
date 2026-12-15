// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "registry.h"
bool store_set_text(strview *target, strview source);
bool store_track_ok(const trackref *track);
bool store_track_copy(plr *player, const plrpatch *patch);
void store_voice_clear(voicestate *voice);
bool store_voice_copy(const voicestate *source, voicestate *out);
void store_clear_track(plr *player);
[[nodiscard]] plr *store_clone_except(const plr *source, bool skip_track, bool skip_voice);
