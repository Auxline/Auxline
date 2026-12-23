// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "audio.h"
static constexpr int taps = 64, radius = taps / 2;
typedef struct resamp resamp;
[[nodiscard]] const resamp *resamplerat(unsigned rate);
void resample(const resamp *r, const float *in, uint64_t first, uint64_t length, unsigned channels, uint64_t position, unsigned count, float *out);
