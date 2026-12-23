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
 uint8_t channels, streams, coupled;
 uint8_t map[8];
 float gain;
 struct nocelt *state[];
};
opusencoder *opusenc(int bitrate) {
 call_once(&init, noinit);
 opusencoder *s = calloc(1, sizeof *s);
 if(s) opusrate(s, bitrate);
 return s;
}
void opusrate(opusencoder *s, int bitrate) { s->bytes = (bitrate + 200) / 400; }
void opusreset(opusencoder *s) { memset(&s->enc, 0, sizeof s->enc); }
int opusencode(opusencoder *s, const float *in, uint8_t *out) { return stereopack(&s->enc, in, out, s->bytes); }
opusdecoder *opusdec(uint8_t channels, uint8_t streams, uint8_t coupled, const uint8_t *mapping, int16_t gainq8) {
 call_once(&init, noinit);
 const size_t count = streams ? streams : 1;
 opusdecoder *s = calloc(1, sizeof *s + count * sizeof *s->state);
 if(!s) return nullptr;
 s->channels = channels;
 s->streams = streams;
 s->coupled = coupled;
 s->gain = powf(10.f, (float)gainq8 / (20 * 256));
 if(streams) memcpy(s->map, mapping, channels);
 return s;
}
void opusdecfree(opusdecoder *s) {
 if(!s) return;
 for(int j = 0; j < (s->streams ? s->streams : 1); ++j) free(s->state[j]);
 free(s);
}
void opusrewind(opusdecoder *s) {
 for(int j = 0; j < (s->streams ? s->streams : 1); ++j)
  if(s->state[j]) wbreset(s->state[j]);
}
static int decode(struct nocelt **state, const uint8_t *data, const struct nopacket *parsed, float *out, int channels, float gain) {
 if(!*state) *state = wbcreate();
 if(!*state) return -1;
 const int n = wbdecode48(*state, data, parsed, out, channels);
 if(gain != 1)
  for(int i = 0; i < n * channels; i++) out[i] *= gain;
 return n;
}
static int mscomponent(const unsigned char *data, int len, bool last, struct nopacket *p, int *consumed) {
 if(last) *consumed = len;
 return packetparse(data, len, p, last ? nullptr : consumed);
}
[[gnu::noinline]] static int msdecode(opusdecoder *s, const uint8_t *data, int len, float *out, int frames) {
 float temp[2 * 5760];
 memset(out, 0, (size_t)frames * (size_t)s->channels * sizeof *out);
 int off = 0;
 for(int j = 0; j < s->streams; j++) {
  struct nopacket p;
  int bytes;
  const uint8_t *part = data + off;
  if(mscomponent(part, len - off, j + 1 == s->streams, &p, &bytes) != frames) return -1;
  const int width = 1 + (j < s->coupled);
  const int k = decode(&s->state[j], part, &p, temp, width, s->gain);
  if(k < 0) return k;
  off += bytes;
  const int base = width == 2 ? 2 * j : j + s->coupled;
  for(int ch = 0; ch < s->channels; ch++) {
   int index = s->map[ch] - base;
   if(index >= 0 && index < width)
    for(int i = 0; i < frames; i++) out[i * s->channels + ch] = temp[i * width + index];
  }
 }
 return frames;
}
int opussamples(const uint8_t *data, int len, unsigned streams) {
 if(streams <= 1) return packetparse(data, len, nullptr, nullptr);
 int frames = 0, off = 0;
 for(unsigned j = 0; j < streams; j++) {
  int bytes, n = mscomponent(data + off, len - off, j + 1 == streams, nullptr, &bytes);
  if(n <= 0 || (j && frames != n)) return -1;
  frames = n;
  off += bytes;
 }
 return frames;
}
int opusdecode(opusdecoder *s, const uint8_t *data, int len, float *out, int frames) {
 if(s->streams) return msdecode(s, data, len, out, frames);
 struct nopacket p;
 if(packetparse(data, len, &p, nullptr) != frames) return -1;
 return decode(&s->state[0], data, &p, out, s->channels, s->gain);
}
