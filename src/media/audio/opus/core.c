// SPDX-License-Identifier: Apache-2.0
#include "celt.h"
#include "opus.h"
#include "uncelt.h"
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
 uint8_t channels;
 float gain;
 struct nocelt *state;
};
opusencoder *opusenc(int bitrate) {
 call_once(&init, noinit);
 opusencoder *s = calloc(1, sizeof *s);
 opusrate(s, bitrate);
 return s;
}
void opusrate(opusencoder *s, int bitrate) { s->bytes = (bitrate + 200) / 400; }
void opusreset(opusencoder *s) { memset(&s->enc, 0, sizeof s->enc); }
int opusencode(opusencoder *s, const float *in, uint8_t *out) { return stereopack(&s->enc, in, out, s->bytes); }
opusdecoder *opusdec(uint8_t channels, int16_t gainq8) {
 call_once(&init, noinit);
 opusdecoder *s = calloc(1, sizeof *s);
 s->channels = channels;
 s->gain = powf(10.f, (float)gainq8 / (20 * 256));
 return s;
}
void opusdecfree(opusdecoder *s) {
 if(!s) return;
 free(s->state);
 free(s);
}
void opusrewind(opusdecoder *s) {
 if(s->state) wbreset(s->state);
}
int opussamples(const uint8_t *data, int len) { return packetparse(data, len, nullptr); }
void opusdecode(opusdecoder *s, const uint8_t *data, int len, float *out) {
 struct nopacket p;
 const int n = packetparse(data, len, &p) * s->channels;
 if(!s->state) s->state = wbcreate();
 wbdecode48(s->state, data, &p, out, s->channels);
 for(int i = 0; s->gain != 1 && i < n; i++) out[i] *= s->gain;
}
