// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../session/registry.h"
#include "../media/media.h"
bool deck_filters_equal(const plr *left, const plr *right);
bool deck_apply_filters(media_pipeline *pipeline, const plr *snapshot);
