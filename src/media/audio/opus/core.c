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
 wb_state *wb;
 float gain;
 int channels;
};
struct OpusMSDecoder {
 int channels, streams, coupled;
 unsigned char map[255];
 OpusDecoder state[];
};
static void fail(int *error, int n) {
 if(error) *error = n;
}
OpusEncoder *opus_encoder_create(int bitrate) {
 call_once(&init, no_init);
 OpusEncoder *s = calloc(1, sizeof *s);
 if(s) opus_rate(s, bitrate);
 return s;
}
void opus_rate(OpusEncoder *s, int bitrate) { s->bytes = (bitrate + opus_byte_rate / 2) / opus_byte_rate; }
void opus_reset(OpusEncoder *s) { memset(&s->enc, 0, sizeof s->enc); }
int opus_encode_float(OpusEncoder *s, const float *in, int n, unsigned char *out, opus_int32 cap) {
 if(n != 960) return opus_bad_arg;
 if(cap < s->bytes) return opus_buf_small;
 int r = no_stereo_10x2(&s->enc, in, out, s->bytes);
 return r > 0 ? r : opus_internal;
}
OpusDecoder *opus_decoder_new(opus_int32 rate, int ch, int *error) {
 if(rate != 48000 || ch < 1 || ch > 2) {
  fail(error, opus_unimplemented);
  return nullptr;
 }
 call_once(&init, no_init);
 OpusDecoder *s = malloc(sizeof *s);
 fail(error, s ? opus_ok : opus_alloc_fail);
 if(s) *s = (OpusDecoder){.gain = 1, .channels = ch};
 return s;
}
void opus_decoder_destroy(OpusDecoder *s) {
 if(s) free(s->wb);
 free(s);
}
void opus_rewind(OpusDecoder *s, int gain) {
 if(s->wb) wb_reset(s->wb);
 s->gain = powf(10.f, (float)gain / (20 * 256));
}
static int decode(OpusDecoder *s, const unsigned char *data, opus_int32 len, const struct no_packet *parsed, float *out, int cap) {
 if(!s->wb) s->wb = wb_create();
 if(!s->wb) return opus_alloc_fail;
 struct no_packet p;
 if(!parsed && len) {
  if(no_packet_parse(data, len, &p, nullptr) <= 0) return opus_invalid_packet;
  parsed = &p;
 }
 int n = parsed ? wb_decode48(s->wb, data, parsed, out, cap, s->channels) : wb_loss48(s->wb, out, cap, s->channels, false);
 if(n < 0) return opus_invalid_packet;
 if(s->gain != 1)
  for(int i = 0; i < n * s->channels; i++) out[i] *= s->gain;
 return n;
}
int opus_decode_float(OpusDecoder *s, const unsigned char *data, opus_int32 len, float *out, int cap) {
 if(cap <= 0 || len < 0 || (!data && len > 0)) return opus_bad_arg;
 return decode(s, data, len, nullptr, out, cap);
}
void opus_ms_free(OpusMSDecoder *s) {
 if(s) {
  for(int j = 0; j < s->streams; j++) free(s->state[j].wb);
  free(s);
 }
}
OpusMSDecoder *opus_ms_create(opus_int32 rate, int ch, int streams, int coupled, const unsigned char *map, int *error) {
 if(rate != 48000 || ch < 1 || ch > 255 || streams < 1 || streams > 255 || coupled < 0 || coupled > streams || streams + coupled > 255 || !map) {
  fail(error, opus_bad_arg);
  return nullptr;
 }
 for(int j = 0; j < ch; j++)
  if(map[j] != 255 && map[j] >= streams + coupled) {
   fail(error, opus_bad_arg);
   return nullptr;
  }
 OpusMSDecoder *s = calloc(1, sizeof *s + (size_t)streams * sizeof *s->state);
 if(!s) {
  fail(error, opus_alloc_fail);
  return nullptr;
 }
 s->channels = ch;
 s->streams = streams;
 s->coupled = coupled;
 memcpy(s->map, map, (size_t)ch);
 call_once(&init, no_init);
 for(int j = 0; j < streams; j++) s->state[j] = (OpusDecoder){.gain = 1, .channels = 1 + (j < coupled)};
 fail(error, opus_ok);
 return s;
}
void opus_ms_rewind(OpusMSDecoder *s, int gain) {
 for(int j = 0; j < s->streams; j++) opus_rewind(&s->state[j], gain);
}
static int ms_component(const unsigned char *data, int len, bool last, struct no_packet *p, int *consumed) {
 if(last) *consumed = len;
 return no_packet_parse(data, len, p, last ? nullptr : consumed);
}
[[gnu::noinline]] static int ms_decode_components(OpusMSDecoder *s, const unsigned char *data, int len, float *out, int frames) {
 float temp[2 * frames];
 memset(out, 0, (size_t)frames * s->channels * sizeof *out);
 int off = 0;
 for(int j = 0; j < s->streams; j++) {
  struct no_packet p;
  int bytes = 0;
  const uint8_t *part = len ? data + off : nullptr;
  if(len && ms_component(part, len - off, j + 1 == s->streams, &p, &bytes) != frames) return opus_invalid_packet;
  int k = decode(&s->state[j], part, bytes, len ? &p : nullptr, temp, frames);
  if(k != frames) return k < 0 ? k : opus_invalid_packet;
  off += bytes;
  int width = 1 + (j < s->coupled), base = width == 2 ? 2 * j : j + s->coupled;
  for(int ch = 0; ch < s->channels; ch++) {
   int index = s->map[ch] - base;
   if(index >= 0 && index < width)
    for(int i = 0; i < frames; i++) out[i * s->channels + ch] = temp[i * width + index];
  }
 }
 return frames;
}
int opus_ms_packet_samples(const unsigned char *data, opus_int32 len, int streams) {
 int frames = 0, off = 0;
 for(int j = 0; j < streams; j++) {
  int bytes, n = ms_component(data + off, len - off, j + 1 == streams, nullptr, &bytes);
  if(n <= 0 || (j && frames != n)) return opus_invalid_packet;
  frames = n;
  off += bytes;
 }
 return frames;
}
int opus_ms_decode(OpusMSDecoder *s, const unsigned char *data, opus_int32 len, float *out, int cap) {
 if(!s || !out || cap <= 0 || len < 0 || (!data && len)) return opus_bad_arg;
 const int frames = len ? opus_ms_packet_samples(data, len, s->streams) : cap;
 if(frames < 0) return frames;
 if(frames > cap) return opus_buf_small;
 if(frames > 5760) return opus_bad_arg;
 return ms_decode_components(s, data, len, out, frames);
}
const char *opus_strerror(int err) {
 if(err == opus_ok) return "OK";
 if(err == opus_invalid_packet) return "unsupported or invalid Opus";
 if(err == opus_internal) return "native Opus encoder error";
 if(err == opus_unimplemented) return "unsupported Opus mode";
 if(err == opus_bad_arg) return "invalid argument";
 if(err == opus_alloc_fail) return "out of memory";
 if(err == opus_buf_small) return "buffer too small";
 return "unknown Opus status";
}
