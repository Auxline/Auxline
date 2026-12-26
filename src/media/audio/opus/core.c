// SPDX-License-Identifier: Apache-2.0
#include "celt.h"
#include "opus.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static once_flag init = ONCE_FLAG_INIT;
struct opustx {
 struct nostate enc;
 int bytes;
};
struct opusrx {
 struct nocelt state;
 float gain;
 uint8_t channels;
};
opustx *opusenc(int bitrate) {
 call_once(&init, noinit);
 opustx *s = calloc(1, sizeof *s);
 opusrate(s, bitrate);
 return s;
}
void opusrate(opustx *s, int bitrate) { s->bytes = (bitrate + 200) / 400; }
void opusreset(opustx *s) { memset(&s->enc, 0, sizeof s->enc); }
void opuswarm(opustx *s, const float *in) {
 for(int i = 0; i < 2 * nosamples; i++) {
  struct nochannel *c = &s->enc.channel[i % 2];
  c->old[i / 2] = in[i] - .85f * c->z;
  c->z = in[i];
 }
}
int encopus(opustx *s, const float *in, uint8_t *out) { return packduo(&s->enc, in, out, s->bytes); }
opusrx *opusdec(uint8_t channels, int16_t gainq8) {
 call_once(&init, noinit);
 opusrx *s = malloc(sizeof *s);
 wbreset(&s->state);
 s->gain = exp2f((float)gainq8 * 0.00064881408f);
 s->channels = channels;
 return s;
}
void opusback(opusrx *s) { wbreset(&s->state); }
int opuslen(const uint8_t *data, int len) { return pktparse(data, len, nullptr); }
void decopus(opusrx *s, const uint8_t *data, int len, float *out) {
 struct nopacket p;
 const int n = pktparse(data, len, &p) * s->channels;
 wbdec48(&s->state, data, &p, out, s->channels);
 for(int i = 0; s->gain != 1 && i < n; i++) out[i] *= s->gain;
}
