// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/media.h"
#include "../voice/voice.h"
typedef struct trackdata {
 atomic_uint refs;
 trackref view;
 strview dub;
} trackdata;
typedef struct plr {
 atomic_uint refs;
 char guild[21];
 bool paused, audiolevels, started, playing;
 int volume, bitrate, fltfade, seekfade, pausefade;
 fltset filters;
 trackdata *track;
 vstate *voice;
 strview userdata;
 uint64_t trackgen, srcrev, vgen, seekgen, pausegen;
 int64_t posms, seekto, endms, playms, seekms;
 vstatus status;
} plr;
[[nodiscard]] plr *plrclone(const plr *p);
void plrfree(plr *p);
void plrtrack(plr *p, const trackref *track, strview dub);
void plrvoice(plr *p, const vstate *voice);
