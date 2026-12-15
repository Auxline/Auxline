// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../config/config.h"
#include "../session/registry.h"
typedef struct ParsedPatch ParsedPatch;
typedef enum patchstatus { patch_ok = 0, patch_invalid, patch_unknown, patch_nomem } patchstatus;
[[nodiscard]] ParsedPatch *patch_parse(const char *data, size_t size, patchstatus *status, bool compat);
[[nodiscard]] plrpatch *patch_value(ParsedPatch *patch);
bool track_requested(const ParsedPatch *patch);
bool id_requested(const ParsedPatch *patch);
bool filters_enabled(const ParsedPatch *patch, uint16_t allowed);
void keep_track(ParsedPatch *patch);
void patch_free(ParsedPatch *patch);
