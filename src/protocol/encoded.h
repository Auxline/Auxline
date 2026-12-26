// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "writer.h"
void trackenc(const trackref *track, json *b);
[[nodiscard]] trackref *trackdec(strview encoded);
