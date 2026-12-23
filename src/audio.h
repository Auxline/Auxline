// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <math.h>
#include <stdint.h>
typedef struct stereomix {
 float ll;
 float lr;
 float rl;
 float rr;
} stereomix;
typedef struct fxdistort {
 float sinoffset;
 float sinscale;
 float cosoffset;
 float cosscale;
 float tanoffset;
 float tanscale;
 float offset;
 float scale;
} fxdistort;
static constexpr uint32_t pcmrate = 48000;
static constexpr uint32_t framesamples = 960;
static constexpr uint32_t mixsamples = framesamples * 2;
static constexpr uint32_t frame_ms = 20;
static constexpr uint32_t eqbands = 15;
enum { opusbps = 256'000, opusmost = opusbps / 400 };
