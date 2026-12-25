// SPDX-License-Identifier: Apache-2.0
#include "celt.h"
#include "opus.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static once_flag init = ONCE_FLAG_INIT;
struct opusencoder {
 struct nostate enc;
 int bytes;
};
struct opusdecoder {
 struct nocelt state;
 float gain;
 uint8_t channels;
};
opusencoder *opusenc(int bitrate) {
 call_once(&init, noinit);
 opusencoder *s = calloc(1, sizeof *s);
 opusrate(s, bitrate);
 return s;
}
void opusrate(opusencoder *s, int bitrate) { s->bytes = (bitrate + 200) / 400; }
void opusreset(opusencoder *s) { memset(&s->enc, 0, sizeof s->enc); }
void opuswarm(opusencoder *s, const float *in) {
 for(int i = 0; i < 2 * nosamples; i++) {
  struct nochannel *c = &s->enc.channel[i % 2];
  c->old[i / 2] = in[i] - .85f * c->z;
  c->z = in[i];
 }
}
int opusencode(opusencoder *s, const float *in, uint8_t *out) { return stereopack(&s->enc, in, out, s->bytes); }
opusdecoder *opusdec(uint8_t channels, int16_t gainq8) {
 call_once(&init, noinit);
 opusdecoder *s = malloc(sizeof *s);
 wbreset(&s->state);
 s->gain = exp2f((float)gainq8 * 0.00064881408f);
 s->channels = channels;
 return s;
}
void opusrewind(opusdecoder *s) { wbreset(&s->state); }
int opussamples(const uint8_t *data, int len) { return packetparse(data, len, nullptr); }
void opusdecode(opusdecoder *s, const uint8_t *data, int len, float *out) {
 struct nopacket p;
 const int n = packetparse(data, len, &p) * s->channels;
 wbdecode48(&s->state, data, &p, out, s->channels);
 for(int i = 0; s->gain != 1 && i < n; i++) out[i] *= s->gain;
}
