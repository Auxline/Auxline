// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "writer.h"
void trackencode(const trackref *track, json *b);
[[nodiscard]] trackref *trackdecode(strview encoded);
