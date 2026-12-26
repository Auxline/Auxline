// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <math.h>
#include <stdint.h>
typedef struct stereomix { float ll, lr, rl, rr; } stereomix;
typedef struct fxdistort { float sinoffset, sinscale, cosoffset, cosscale, tanoffset, tanscale, offset, scale; } fxdistort;
static constexpr uint32_t pcmrate= 48000, framelen= 960, mixlen= framelen * 2, framems= 20, eqbands= 15;
enum { opusbps= 256'000, opusmost= 1276 };
enum fltid { eqflt, timeflt, tremflt, vibflt, rotflt, distflt, mixflt, lowflt, verbflt, nflt };
static const char *const fltnames[]= {
"equalizer", "timescale", "tremolo", "vibrato", "rotation", "distortion", "channelMix", "lowPass", "reverb",
};
