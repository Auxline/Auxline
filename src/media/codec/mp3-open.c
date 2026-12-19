// SPDX-License-Identifier: Apache-2.0
#include "mp3-state.h"
#include <stddefer.h>
#include "id3-smpb.h"
#include "byte-order.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
static constexpr uint64_t mp3_decoder_delay = 529;
static mediastatus read_id3(MediaMp3Decoder *decoder, uint8_t **raw, size_t *raw_size) {
 uint8_t header[10];
 size_t received = 0;
 mediastatus status = mp3_read_at(decoder, 0, header, sizeof(header), &received);
 if(status != media_ok || received < sizeof(header)) return status;
 const size_t tag_size = id3_tag_size(header);
 if(header[3] < 3 || !tag_size || tag_size > decoder->stream_size) return media_ok;
 uint8_t *tag = malloc(tag_size);
 if(!tag) return media_oom;
 status = mp3_read_at(decoder, 0, tag, tag_size, &received);
 if(status != media_ok || received != tag_size) {
  free(tag);
  return status != media_ok ? status : invalid_media;
 }
 *raw = tag;
 *raw_size = tag_size;
 return media_ok;
}
typedef struct mp3tag {
 bool present;
 bool lame;
 uint64_t frames;
 uint32_t delay;
 uint32_t padding;
} mp3tag;
static mp3tag parse_info_tag(const uint8_t *frame, size_t size, const l3_header *header) {
 mp3tag tag = {};
 const size_t xing = 4U + (header->crc ? 2 : 0) + header->side_info_bytes;
 if(size >= xing + 8U && (!memcmp(frame + xing, "Xing", 4) || !memcmp(frame + xing, "Info", 4))) {
  const uint32_t flags = read_be32(frame + xing + 4U);
  size_t cursor = xing + 8U;
  tag.present = true;
  if(flags & 1U) {
   if(size < cursor + 4U) return (mp3tag){};
   tag.frames = read_be32(frame + cursor);
   cursor += 4;
  }
  cursor += (flags & 2U) != 0 ? 4 : 0;
  cursor += (flags & 4U) != 0 ? 100 : 0;
  cursor += (flags & 8U) != 0 ? 4 : 0;
  if(size >= cursor + 24U && (!memcmp(frame + cursor, "LAME", 4) || !memcmp(frame + cursor, "Lavc", 4))) {
   const uint8_t *gapless = frame + cursor + 21U;
   tag.lame = true;
   tag.delay = ((uint32_t)gapless[0] << 4U) | ((uint32_t)gapless[1] >> 4U);
   tag.padding = (((uint32_t)gapless[1] & 0x0FU) << 8U) | gapless[2];
  }
  return tag;
 }
 if(size >= 36U + 18U && !memcmp(frame + 36U, "VBRI", 4)) {
  tag.present = true;
  tag.frames = read_be32(frame + 36U + 14U);
 }
 return tag;
}
static uint64_t hint_samples(const MediaMp3Decoder *decoder, int64_t duration_ms, uint64_t trim) {
 uint64_t numerator;
 if(ckd_mul(&numerator, (uint64_t)duration_ms, decoder->sample_rate) || ckd_add(&numerator, numerator, trim * 1000)) return 0;
 const uint64_t denominator = (uint64_t)decoder->frame_samples * 1000;
 const uint64_t frames = numerator / denominator + (numerator % denominator != 0);
 const uint64_t raw = frames * decoder->frame_samples;
 if(raw <= trim) return 0;
 const uint64_t samples = raw - trim;
 uint64_t scaled;
 return !ckd_mul(&scaled, samples, 1000) && scaled / decoder->sample_rate == (uint64_t)duration_ms ? samples : 0;
}
static mediastatus locate_first_frame(MediaMp3Decoder *decoder, uint64_t search_start, l3_header *header, mp3tag *tag) {
 uint8_t *window = malloc(65536);
 size_t received = 0;
 if(!window) return media_oom;
 defer free(window);
 mediastatus status = mp3_read_at(decoder, search_start, window, 65536, &received);
 if(status != media_ok) return status;
 const uint8_t *frame = l3_find_header(window, (int)received, header);
 if(!frame) return no_source;
 const size_t offset = (size_t)(frame - window);
 memcpy(decoder->first_header, frame, sizeof(decoder->first_header));
 const size_t available = received - offset < header->frame_bytes ? received - offset : header->frame_bytes;
 *tag = parse_info_tag(frame, available, header);
 decoder->walk_offset = search_start + offset + (tag->present ? header->frame_bytes : 0);
 if(tag->present) {
  uint8_t next[4];
  status = mp3_read_at(decoder, decoder->walk_offset, next, sizeof(next), &received);
  if(status != media_ok) return status;
  if(received == sizeof(next) && headers_match(decoder->first_header, next)) memcpy(decoder->first_header, next, sizeof(next));
 }
 return media_ok;
}
mediastatus mp3_open(const demux_source *source, void *opaque, mediainfo *info) {
 MediaMp3Decoder *decoder = opaque;
 mediastatus status;
 const int64_t want_duration_ms = source->want_duration_ms;
 uint8_t *id3 = nullptr;
 size_t id3_size = 0;
 l3_header header;
 mp3tag tag;
 defer free(id3);
 decoder->io_view = source->io;
 decoder->io_origin = source->origin;
 decoder->stream_size = source->size - source->origin;
 if(decoder->stream_size > INT64_MAX) return no_source;
 const iorc io_status = id3_audio_end(decoder->io_view, decoder->io_origin, decoder->stream_size, &decoder->audio_end);
 if(io_status != io_ok) return packet_status(io_status);
 status = read_id3(decoder, &id3, &id3_size);
 if(status != media_ok) return status;
 status = locate_first_frame(decoder, id3_size, &header, &tag);
 if(status != media_ok) return status;
 if(decoder->walk_offset >= decoder->audio_end) return invalid_media;
 if(header.sample_rate < 8000 || header.sample_rate > 48000) return no_source;
 decoder->sample_rate = header.sample_rate;
 decoder->frame_samples = header.frame_samples;
 itunes_gapless id3_gapless = {};
 const bool has_id3_gapless = !tag.lame && id3 && parse_id3_smpb(id3, id3_size, &id3_gapless);
 const uint64_t trim = tag.lame ? (uint64_t)tag.delay + tag.padding : tag.present ? mp3_decoder_delay : 0;
 decoder->raw_begin = tag.present ? mp3_decoder_delay + (tag.lame ? tag.delay : 0) : 0;
 uint64_t samples = !tag.frames && want_duration_ms > 0 && !has_id3_gapless ? hint_samples(decoder, want_duration_ms, trim) : 0;
 const bool used_hint = samples != 0;
 if(!used_hint) {
  uint64_t frames = tag.frames;
  if(!frames) {
   status = mp3_walk(decoder, UINT64_MAX - 1U);
   if(status != media_ok) return status;
   frames = decoder->walked_frames;
  }
  uint64_t raw;
  if(!frames || ckd_mul(&raw, frames, decoder->frame_samples)) return no_source;
  if(trim >= raw) return invalid_media;
  samples = raw - trim;
  if(has_id3_gapless && id3_gapless.padding >= mp3_decoder_delay && id3_gapless.priming <= raw && id3_gapless.content <= raw - id3_gapless.priming &&
     id3_gapless.padding == raw - id3_gapless.priming - id3_gapless.content) {
   decoder->raw_begin = id3_gapless.priming + mp3_decoder_delay;
   samples = id3_gapless.content;
  }
 }
 if(!samples || samples > UINT64_C(414'720'000'000) * decoder->sample_rate / pcm_rate) return no_source;
 status = mp3_reposition(decoder, 0);
 if(status != media_ok) return status;
 status = pcm_start(&decoder->cursor, header.channels, decoder->sample_rate, samples);
 if(status != media_ok) return status;
 pcm_info_set(info, header.channels, used_hint ? want_duration_ms : (int64_t)(samples * 1000 / decoder->sample_rate));
 return media_ok;
}
