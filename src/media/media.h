// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "fxnames.h"
#include "../trackref.h"
#include "../audio.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
static constexpr uint32_t envbins = 32, bandcount = 8;
typedef atomic_bool stopflag;
typedef struct playid playid;
typedef struct mediain mediain;
typedef struct mediapipe mediapipe;
typedef enum mstatus : uint8_t { mediaok, nosource, nomatch, badmedia, nonetwork, noaccess, nomemory, cancelled, timedout, mediaeof } mstatus;
static inline mstatus blame(const char **why, mstatus status, const char *text) {
 *why = text;
 return status;
}
typedef struct frameview {
 const uint8_t *data;
 size_t size;
 uint64_t samplepos;
} frameview;
typedef struct fxreverb { float mix, decay, damping; } fxreverb;
typedef struct fxtime { float speed, pitch, rate; } fxtime;
typedef struct fxtremolo { float frequency, depth; } fxtremolo;
typedef struct fltset {
 unsigned present;
 float smoothing, rotation;
 fxreverb reverb;
 stereomix channelmix;
 fxdistort distortion;
 fxtremolo tremolo, vibrato;
 fxtime timescale;
 float gains[eqbands];
} fltset;
typedef struct metersnap { float rms[2], maxpeak[2], envelope[2][envbins], probes[2][bandcount]; } metersnap;
static inline bool gaveup(const stopflag *token) { return token && atomic_load_explicit(token, memory_order_acquire); }
static inline void cancelnow(stopflag *token) { atomic_store_explicit(token, true, memory_order_release); }
mstatus pickplay(const trackref *track, mstatus failed, stopflag *cancel, playid **out, const char **why);
mstatus playsrc(const playid *id, uint32_t attempt, stopflag *cancel, strview dub, mediain **out, const char **why);
void inputfree(mediain *input);
typedef struct pipeopts {
 const trackref *track;
 int64_t startms, endms;
 int bitrate;
 unsigned fadelen;
} pipeopts;
mstatus pipeopen(const pipeopts *options, mediain *input, mediapipe **out, const char **why);
mstatus pipeseek(mediapipe *p, int64_t ms, const char **why);
mstatus pipeend(mediapipe *p, int64_t endms, int64_t resumems, bool *more, const char **why);
mstatus pipenext(mediapipe *p, frameview *frame, const char **why);
void piperamp(mediapipe *p, unsigned ms, bool in);
int ramping(const mediapipe *p);
void pipevol(mediapipe *p, int volume);
void piperate(mediapipe *p, int bitrate);
void pipeease(mediapipe *p, unsigned frames);
void pipeflt(mediapipe *p, const fltset *v);
void levelson(mediapipe *p, bool on);
[[nodiscard]] const metersnap *lvltake(mediapipe *p);
void pipefree(mediapipe *p);
