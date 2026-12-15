// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../protocol/track-codec.h"
bool route_session(strview path, strview *session_id);
bool route_players(strview path, strview *session_id);
bool route_player(strview path, strview *session_id, strview *guild_id);
bool route_load_id(strview query, char *output, size_t capacity, size_t *size);
bool route_track(strview query, const char *key, char *output, size_t capacity, size_t *size);
bool route_no_replace(strview query, bool *no_replace);
