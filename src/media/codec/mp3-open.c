// SPDX-License-Identifier: Apache-2.0
#include "mp3-state.h"
#include "id3-smpb.h"
#include "byte-order.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
static constexpr uint64_t mp3_decoder_delay = 529;
static mediastatus read_id3(MediaMp3Decoder *decoder, uint8_t **raw, size_t *raw_size) {
 uint8_t header[10];
 size_t received = 0;
 *raw = nullptr;
 *raw_size = 0;
 mediastatus status = mp3_read_at(decoder, 0, header, sizeof(header), &received);
 if(status != media_ok || received < sizeof(header)) return status;
 const size_t tag_size = id3_tag_size(header);
 if(header[3] < 3 || !tag_size || tag_size >= 256UL * 1024UL || tag_size > decoder->stream_size) return media_ok;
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
 bool has_frames;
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
  if((flags & 1U)) {
   if(size < cursor + 4U) return (mp3tag){};
   tag.frames = read_be32(frame + cursor);
   tag.has_frames = tag.frames != 0;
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
  tag.has_frames = tag.frames != 0;
 }
 return tag;
}
static bool hint_samples(MediaMp3Decoder *decoder, int64_t duration_ms, uint64_t trim) {
 uint64_t duration_scaled = 0;
 uint64_t trim_scaled = 0;
 uint64_t numerator = 0;
 uint64_t denominator = 0;
 uint64_t total_frames = 0;
 uint64_t raw_total = 0;
 uint64_t source_samples = 0;
 uint64_t rebuilt_duration = 0;
 if(duration_ms <= 0 || !decoder->sample_rate || !decoder->frame_samples) return false;
 if(ckd_mul(&duration_scaled, (uint64_t)duration_ms, (uint64_t)decoder->sample_rate) || ckd_mul(&trim_scaled, trim, 1000) || ckd_add(&numerator, duration_scaled, trim_scaled) ||
    ckd_mul(&denominator, (uint64_t)decoder->frame_samples, 1000) || !denominator)
  return false;
 total_frames = numerator / denominator;
 if(numerator % denominator != 0 && ckd_add(&total_frames, total_frames, 1)) return false;
 if(!total_frames || ckd_mul(&raw_total, total_frames, (uint64_t)decoder->frame_samples) || raw_total <= trim) return false;
 source_samples = raw_total - trim;
 if(ckd_mul(&rebuilt_duration, source_samples, 1000) || rebuilt_duration / (uint64_t)decoder->sample_rate != (uint64_t)duration_ms) return false;
 decoder->source_samples = source_samples;
 return true;
}
static mediastatus locate_first_frame(MediaMp3Decoder *decoder, uint64_t search_start, l3_header *header, mp3tag *tag) {
 uint8_t *window = malloc(65536);
 size_t received = 0;
 if(!window) return media_oom;
 mediastatus status = mp3_read_at(decoder, search_start, window, 65536, &received);
 if(status != media_ok) {
  free(window);
  return status;
 }
 const uint8_t *frame = l3_find_header(window, (int)received, header);
 if(!frame) {
  free(window);
  return no_source;
 }
 const size_t offset = (size_t)(frame - window);
 memcpy(decoder->first_header, frame, sizeof(decoder->first_header));
 const size_t available = received - offset < header->frame_bytes ? received - offset : header->frame_bytes;
 *tag = parse_info_tag(frame, available, header);
 decoder->audio_start = search_start + offset + (tag->present ? header->frame_bytes : 0);
 free(window);
 if(tag->present) {
  uint8_t next[4];
  status = mp3_read_at(decoder, decoder->audio_start, next, sizeof(next), &received);
  if(status != media_ok) return status;
  if(received == sizeof(next) && headers_match(decoder->first_header, next)) memcpy(decoder->first_header, next, sizeof(next));
 }
 return media_ok;
}
mediastatus mp3_open_view(const ioref *view, int64_t want_duration_ms, MediaMp3Decoder **decoder_out, pcm_info *info) {
 MediaMp3Decoder *decoder;
 mediastatus status;
 uint64_t file_size = 0;
 bool size_known = false;
 uint8_t *id3 = nullptr;
 size_t id3_size = 0;
 l3_header header;
 mp3tag tag;
 uint64_t total_frames = 0;
 uint64_t raw_total = 0;
 bool used_hint = false;
 *decoder_out = nullptr;
 *info = (typeof(*info)){};
 decoder = calloc(1, sizeof(*decoder));
 if(!decoder) return media_oom;
 decoder->io_view = *view;
 iorc io_status = io_view_tell(&decoder->io_view, &decoder->io_origin);
 if(io_status == io_ok) io_status = io_view_size(&decoder->io_view, &file_size, &size_known);
 if(io_status != io_ok) {
  status = packet_status(io_status);
  goto failure;
 }
 if(!size_known) {
  status = no_source;
  goto failure;
 }
 if(file_size <= decoder->io_origin) {
  status = invalid_media;
  goto failure;
 }
 decoder->stream_size = file_size - decoder->io_origin;
 if(decoder->stream_size > INT64_MAX) {
  status = no_source;
  goto failure;
 }
 decoder->audio_end = decoder->stream_size;
 io_status = id3_audio_end(&decoder->io_view, decoder->io_origin, decoder->stream_size, &decoder->audio_end);
 if(io_status != io_ok) {
  status = packet_status(io_status);
  goto failure;
 }
 status = read_id3(decoder, &id3, &id3_size);
 if(status != media_ok) goto failure;
 status = locate_first_frame(decoder, id3_size, &header, &tag);
 if(status != media_ok) goto failure;
 if(decoder->audio_start >= decoder->audio_end) {
  status = invalid_media;
  goto failure;
 }
 if(header.sample_rate < 8000 || header.sample_rate > 48000) {
  status = no_source;
  goto failure;
 }
 decoder->sample_rate = header.sample_rate;
 decoder->channels = header.channels;
 decoder->frame_samples = header.frame_samples;
 decoder->walk_offset = decoder->audio_start;
 itunes_gapless id3_gapless = {};
 const bool has_id3_gapless = !tag.lame && id3 && parse_id3_smpb(id3, id3_size, &id3_gapless);
 const uint64_t trim = tag.lame ? (uint64_t)tag.delay + tag.padding : tag.present ? mp3_decoder_delay : 0;
 decoder->raw_begin = tag.present ? mp3_decoder_delay + (tag.lame ? tag.delay : 0) : 0;
 if(tag.has_frames) {
  total_frames = tag.frames;
 } else if(want_duration_ms > 0 && !has_id3_gapless && hint_samples(decoder, want_duration_ms, trim)) {
  used_hint = true;
 } else {
  status = mp3_walk(decoder, UINT64_MAX - 1U);
  if(status != media_ok) goto failure;
  total_frames = decoder->walked_frames;
 }
 if(!used_hint) {
  if(!total_frames || ckd_mul(&raw_total, total_frames, (uint64_t)decoder->frame_samples)) {
   status = no_source;
   goto failure;
  }
  if(tag.present && trim >= raw_total) {
   status = invalid_media;
   goto failure;
  }
  decoder->source_samples = raw_total - trim;
 }
 if(has_id3_gapless && id3_gapless.padding >= mp3_decoder_delay && id3_gapless.priming <= raw_total && id3_gapless.content <= raw_total - id3_gapless.priming &&
    id3_gapless.padding == raw_total - id3_gapless.priming - id3_gapless.content && id3_gapless.priming + mp3_decoder_delay <= raw_total - id3_gapless.content) {
  decoder->raw_begin = id3_gapless.priming + mp3_decoder_delay;
  decoder->source_samples = id3_gapless.content;
 }
 free(id3);
 id3 = nullptr;
 if(!decoder->source_samples || decoder->source_samples > UINT64_C(414'720'000'000) * decoder->sample_rate / 48000U) {
  status = no_source;
  goto failure;
 }
 status = mp3_reposition(decoder, 0);
 if(status != media_ok) goto failure;
 info->source_samples = decoder->source_samples;
 info->output_samples = (decoder->source_samples * UINT64_C(48000) + decoder->sample_rate - 1) / decoder->sample_rate;
 info->duration_ms = used_hint && !tag.has_frames ? (uint64_t)want_duration_ms : decoder->source_samples * UINT64_C(1000) / decoder->sample_rate;
 info->sample_rate = decoder->sample_rate;
 info->channels = decoder->channels;
 info->pcm_normalized = decoder->sample_rate == pcm_rate;
 *decoder_out = decoder;
 return media_ok;
failure:
 free(id3);
 mp3_decoder_close(decoder);
 return status;
}
