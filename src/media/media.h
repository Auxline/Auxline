// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "fxnames.h"
#include "../trackref.h"
#include "../audio.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
static constexpr uint32_t envbins = 32;
static constexpr uint32_t meterbands = 8;
typedef atomic_bool stopflag;
typedef struct playid playid;
typedef struct mediain mediain;
typedef struct mediapipe mediapipe;
typedef enum mediastatus : uint8_t {
 mediaok,
 nosource,
 nomatch,
 badmedia,
 baddecode,
 badencode,
 nonetwork,
 noaccess = 8,
 nomemory = 10,
 cancelled,
 timedout,
 mediaeof
} mediastatus;
static inline mediastatus blame(const char **why, mediastatus status, const char *text) {
 *why = text;
 return status;
}
typedef struct frameview {
 const uint8_t *data;
 size_t size;
 uint64_t samplepos;
} frameview;
typedef struct fxreverb {
 float mix;
 float decay;
 float damping;
} fxreverb;
typedef struct fxtime {
 float speed;
 float pitch;
 float rate;
} fxtime;
typedef struct fxtremolo {
 float frequency;
 float depth;
} fxtremolo;
typedef struct filterset {
 unsigned present;
 float smoothing, rotation;
 fxreverb reverb;
 stereomix channelmix;
 fxdistort distortion;
 fxtremolo tremolo, vibrato;
 fxtime timescale;
 float gains[eqbands];
} filterset;
typedef struct metersnap {
 float rms[2];
 float samplepeak[2];
 float envelope[2][envbins];
 float freqprobes[2][meterbands];
} metersnap;
static inline bool gaveup(const stopflag *token) { return token && atomic_load_explicit(token, memory_order_acquire); }
static inline void cancelnow(stopflag *token) { atomic_store_explicit(token, true, memory_order_release); }
mediastatus pickplay(const trackref *track, mediastatus failed, stopflag *cancel, playid **out, const char **why);
mediastatus resolveplay(const playid *id, uint32_t attempt, stopflag *cancel, strview dub, mediain **out, const char **why);
void inputfree(mediain *input);
typedef struct pipeopts {
 const trackref *track;
 int64_t start_ms, end_ms;
 int bitrate;
 unsigned fadeframes;
} pipeopts;
enum rampkind { seekfade, pausefade };
mediastatus pipeopen(const pipeopts *options, mediain *input, mediapipe **out, const char **why);
mediastatus pipeseek(mediapipe *p, int64_t ms, const char **why);
mediastatus pipeend(mediapipe *p, int64_t end_ms, int64_t resume_ms, bool *more, const char **why);
mediastatus pipenext(mediapipe *p, frameview *frame, const char **why);
void piperamp(mediapipe *p, enum rampkind kind, unsigned ms, bool in);
int piperamping(const mediapipe *p, enum rampkind kind);
void pipevolume(mediapipe *p, int volume);
void pipebitrate(mediapipe *p, int bitrate);
void pipesmooth(mediapipe *p, unsigned frames);
void pipefilters(mediapipe *p, const filterset *v);
void levelson(mediapipe *p, bool on);
[[nodiscard]] const metersnap *levelstake(mediapipe *p);
void pipefree(mediapipe *p);
