// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/media.h"
#include <stdatomic.h>
typedef struct vstate {
 atomic_uint refs;
 strview token, session, endpoint, channel;
} vstate;
typedef struct vstatus {
 bool ready, waitdave;
 uint16_t closecode;
 int64_t pingms;
 const char *fault;
} vstatus;
typedef struct trackdata {
 atomic_uint refs;
 trackref view;
 strview encoded, dub;
} trackdata;
typedef struct plr {
 atomic_uint refs;
 char guild[21];
 bool paused, audiolevels, started, playing;
 int volume, bitrate, fltfade, seekfade, pausefade;
 fltset filters;
 trackdata *track;
 vstate *voice;
 strview userdata, next;
 uint64_t trackgen, srcrev, vgen, seekgen, pausegen;
 int64_t posms, seekto, endms, playms, seekms;
 vstatus status;
} plr;
[[nodiscard]] plr *plrclone(const plr *p);
void plrfree(plr *p);
void plrtext(strview *to, strview from);
void plrtrack(plr *p, const trackref *track, strview encoded, strview dub);
void plrvoice(plr *p, const vstate *voice);
