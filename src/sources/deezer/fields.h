// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "ascii.h"
#include "../json.h"
#include <string.h>
strview deezer_artwork(yyjson_val *metadata, bool album);
bool deezer_kind_matches(yyjson_val *metadata, strview expected);
bool deezer_valid_id(strview id);
bool deezer_item_id(yyjson_val *item, char buffer[21], strview *id);
bool deezer_parse_track(yyjson_val *metadata, strview id, trackref *track, char uri[64], char isrc[13]);
