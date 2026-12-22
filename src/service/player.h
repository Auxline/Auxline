// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../config/config.h"
#include "../session/registry.h"
typedef struct parsedpatch parsedpatch;
typedef enum patchstatus { patch_ok = 0, patch_invalid, patch_nomem } patchstatus;
[[nodiscard]] parsedpatch *patch_parse(const char *data, size_t size, patchstatus *status, bool compat);
[[nodiscard]] plrpatch *patch_value(parsedpatch *patch);
bool track_requested(const parsedpatch *patch);
bool filters_enabled(const parsedpatch *patch, uint16_t allowed);
void keep_track(parsedpatch *patch);
void patch_free(parsedpatch *patch);
