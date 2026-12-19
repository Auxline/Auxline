// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/media.h"
#include "../ws/server.h"
void load_tracks(media_resolver *resolver, strview query, bool v1, ws_reply *response);
