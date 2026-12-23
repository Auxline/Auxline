// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/media.h"
#include <stdatomic.h>
typedef struct voicestate {
 atomic_uint refs;
 strview token, session, endpoint, channel;
} voicestate;
typedef struct voicestatus {
 bool ready, waitdave;
 uint16_t closecode;
 int64_t ping_ms;
 const char *fault;
} voicestatus;
typedef struct trackdata {
 atomic_uint refs;
 trackref view;
 strview encoded, dub;
} trackdata;
typedef struct plr {
 atomic_uint refs;
 char guild[21];
 bool paused, audiolevels, started, playing;
 int volume, bitrate, filterfade, seekfade, pausefade;
 filterset filters;
 trackdata *track;
 voicestate *voice;
 strview userdata, next;
 uint64_t trackgen, srcrev, voicegen, seekgen, pausegen;
 int64_t position_ms, seekto, end_ms, play_ms, seek_ms;
 voicestatus status;
} plr;
[[nodiscard]] plr *plrclone(const plr *p);
void plrfree(plr *p);
bool plrtext(strview *to, strview from);
bool plrtrack(plr *p, const trackref *track, strview encoded, strview dub);
bool plrvoice(plr *p, const voicestate *voice);
