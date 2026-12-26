// SPDX-License-Identifier: Apache-2.0
#pragma once
static constexpr u32 envbins= 32, bandcount= 8;
typedef abool stopflag;
typedef struct playid playid;
typedef struct mediain mediain;
typedef struct mediapipe mediapipe;
typedef enum mstatus : u8 { mediaok, nosource, nomatch, badmedia, nonetwork, noaccess, nomemory, cancelled, timedout, mediaeof } mstatus;
static inline mstatus blame(const char **why, mstatus status, const char *text) {
 *why= text;
 return status;
}
typedef struct frameview {
 const u8 *data;
 uz size;
 u64 samplepos;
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
static inline bool gaveup(const stopflag *token) { return token && aload(token, acq); }
static inline void cancelnow(stopflag *token) { astore(token, true, rel); }
mstatus pickplay(const trackref *track, mstatus failed, stopflag *cancel, playid **out, const char **why);
mstatus playsrc(const playid *id, u32 attempt, stopflag *cancel, strview dub, mediain **out, const char **why);
void inputfree(mediain *input);
typedef struct pipeopts {
 const trackref *track;
 i64 startms, endms;
 int bitrate;
 unsigned fadelen;
} pipeopts;
mstatus pipeopen(const pipeopts *options, mediain *input, mediapipe **out, const char **why);
mstatus pipeseek(mediapipe *p, i64 ms, const char **why);
mstatus pipeend(mediapipe *p, i64 endms, i64 resumems, bool *more, const char **why);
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
