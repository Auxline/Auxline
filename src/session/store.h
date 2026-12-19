// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "registry.h"
bool store_text_copy(strview source, strview *out);
bool store_track_copy(plr *player, const plrpatch *patch);
bool store_voice_copy(plr *player, const voicestate *source);
void store_clear_track(plr *player);
[[nodiscard]] plr *store_clone(const plr *source, const plrpatch *patch);
