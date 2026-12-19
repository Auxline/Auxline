// SPDX-License-Identifier: Apache-2.0
#include "celt.h"
#include "abi.h"
#include "celt-decode.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
static once_flag init = ONCE_FLAG_INIT;
struct OpusEncoder {
 struct no_state enc;
 int bytes;
};
struct OpusDecoder {
 uint8_t channels, streams, coupled;
 uint8_t map[8];
 float gain;
 wb_state *state[];
};
OpusEncoder *opus_encoder_create(int bitrate) {
 call_once(&init, no_init);
 OpusEncoder *s = calloc(1, sizeof *s);
 if(s) opus_rate(s, bitrate);
 return s;
}
void opus_rate(OpusEncoder *s, int bitrate) { s->bytes = (bitrate + opus_byte_rate / 2) / opus_byte_rate; }
void opus_reset(OpusEncoder *s) { memset(&s->enc, 0, sizeof s->enc); }
int opus_encode_float(OpusEncoder *s, const float *in, uint8_t *out) {
 const int bytes = no_stereo_10x2(&s->enc, in, out, s->bytes);
 return bytes > 0 ? bytes : opus_internal;
}
OpusDecoder *opus_decoder_create(uint8_t channels, uint8_t streams, uint8_t coupled, const uint8_t *mapping, int16_t gain_q8) {
 call_once(&init, no_init);
 const size_t count = streams ? streams : 1;
 OpusDecoder *s = calloc(1, sizeof *s + count * sizeof *s->state);
 if(!s) return nullptr;
 s->channels = channels;
 s->streams = streams;
 s->coupled = coupled;
 s->gain = powf(10.f, (float)gain_q8 / (20 * 256));
 if(streams) memcpy(s->map, mapping, channels);
 return s;
}
void opus_decoder_destroy(OpusDecoder *s) {
 if(!s) return;
 for(int j = 0; j < (s->streams ? s->streams : 1); ++j) free(s->state[j]);
 free(s);
}
void opus_rewind(OpusDecoder *s) {
 for(int j = 0; j < (s->streams ? s->streams : 1); ++j)
  if(s->state[j]) wb_reset(s->state[j]);
}
static int decode(wb_state **state, const uint8_t *data, const struct no_packet *parsed, float *out, int frames, int channels, float gain) {
 if(!*state) *state = wb_create();
 if(!*state) return opus_alloc_fail;
 const int n = wb_decode48(*state, data, parsed, out, frames, channels);
 if(n < 0) return opus_invalid_packet;
 if(gain != 1)
  for(int i = 0; i < n * channels; i++) out[i] *= gain;
 return n;
}
static int ms_component(const unsigned char *data, int len, bool last, struct no_packet *p, int *consumed) {
 if(last) *consumed = len;
 return no_packet_parse(data, len, p, last ? nullptr : consumed);
}
[[gnu::noinline]] static int ms_decode_components(OpusDecoder *s, const uint8_t *data, int len, float *out, int frames) {
 float temp[2 * 5760];
 memset(out, 0, (size_t)frames * (size_t)s->channels * sizeof *out);
 int off = 0;
 for(int j = 0; j < s->streams; j++) {
  struct no_packet p;
  int bytes;
  const uint8_t *part = data + off;
  if(ms_component(part, len - off, j + 1 == s->streams, &p, &bytes) != frames) return opus_invalid_packet;
  const int width = 1 + (j < s->coupled);
  const int k = decode(&s->state[j], part, &p, temp, frames, width, s->gain);
  if(k != frames) return k < 0 ? k : opus_invalid_packet;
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
int opus_packet_samples(const uint8_t *data, int len, unsigned streams) {
 if(streams <= 1) {
  const int frames = no_packet_parse(data, len, nullptr, nullptr);
  return frames < 0 ? opus_invalid_packet : frames;
 }
 int frames = 0, off = 0;
 for(unsigned j = 0; j < streams; j++) {
  int bytes, n = ms_component(data + off, len - off, j + 1 == streams, nullptr, &bytes);
  if(n <= 0 || (j && frames != n)) return opus_invalid_packet;
  frames = n;
  off += bytes;
 }
 return frames;
}
int opus_decode_float(OpusDecoder *s, const uint8_t *data, int len, float *out, int frames) {
 if(s->streams) return ms_decode_components(s, data, len, out, frames);
 struct no_packet p;
 if(no_packet_parse(data, len, &p, nullptr) != frames) return opus_invalid_packet;
 return decode(&s->state[0], data, &p, out, frames, s->channels, s->gain);
}
const char *opus_strerror(int err) {
 if(err == opus_invalid_packet) return "unsupported or invalid Opus";
 if(err == opus_internal) return "native Opus encoder error";
 if(err == opus_alloc_fail) return "out of memory";
 return "unknown Opus status";
}
