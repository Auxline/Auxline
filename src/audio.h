// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <math.h>
#include <stdint.h>
typedef struct stereomix { float ll, lr, rl, rr; } stereomix;
typedef struct fxdistort { float sinoffset, sinscale, cosoffset, cosscale, tanoffset, tanscale, offset, scale; } fxdistort;
static constexpr uint32_t pcmrate = 48000, framesamples = 960, mixsamples = framesamples * 2, frame_ms = 20, eqbands = 15;
enum { opusbps = 256'000, opusmost = opusbps / 400 };
