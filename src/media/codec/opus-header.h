// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "demux.h"
bool parse_opus_head(const uint8_t *bytes, size_t size, mediainfo *info, uint16_t *preskip);
