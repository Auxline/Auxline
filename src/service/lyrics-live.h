// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "service.h"
unsigned int lyrics_subscribe(Service *service, strview session_id, strview guild_id, bool enabled, uint64_t now_ms);
void lyrics_tick(Service *service, uint64_t now_ms);
void lyrics_disconnect(Service *service, strview session_id);
void lyrics_drop(Service *service);
