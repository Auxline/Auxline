// SPDX-License-Identifier: Apache-2.0
#include "state.h"
#include "grow.h"
#include "../demux.h"
#include "bytes.h"
#include <string.h>
#include <stddef.h>
static bool parse_opus_head(const uint8_t *bytes, size_t size, mediainfo *info, uint16_t *preskip) {
 if(size < 19 || memcmp(bytes, "OpusHead", 8)) return false;
 const uint8_t version = bytes[8];
 const uint8_t channels = bytes[9];
 const uint8_t family = bytes[18];
 if(!version || version > 15 || !channels) return false;
 mediainfo parsed = {.codec = codec_opus, .channels = channels, .mapping_family = family};
 const uint16_t gain_bits = media_read_le16(bytes + 16);
 memcpy(&parsed.opus_gain_q8, &gain_bits, sizeof(parsed.opus_gain_q8));
 if(!family) {
  if(channels > 2 || (version == 1 && size != 19)) return false;
 } else {
  if(family != 1 || channels > 8) return false;
  const size_t required = 21u + (size_t)channels;
  if(size < required || (version == 1 && size != required)) return false;
  const uint8_t streams = bytes[19];
  const uint8_t coupled = bytes[20];
  if(!streams || coupled > streams || streams + coupled > channels) return false;
  parsed.opus_streams = streams;
  parsed.coupled_streams = coupled;
  for(uint8_t channel = 0; channel < channels; ++channel) {
   const uint8_t index = bytes[21u + channel];
   if(index != UINT8_MAX && index >= (uint8_t)(streams + coupled)) return false;
   parsed.opus_mapping[channel] = index;
  }
 }
 *info = parsed;
 *preskip = media_read_le16(bytes + 10);
 return true;
}
static mediastatus webm_float(webmdemux *demuxer, const ebml_element *element, double *value) {
 uint64_t bits = 0;
 *value = 0.0;
 const uint64_t size = element->end - element->data;
 if(size != 4 && size != 8) return invalid_media;
 mediastatus status = webm_int(demuxer, element, &bits);
 if(status != media_ok) return status;
 if(size == 4) {
  const uint32_t narrow = (uint32_t)bits;
  float result = 0.0f;
  memcpy(&result, &narrow, sizeof(result));
  *value = (double)result;
 } else {
  memcpy(value, &bits, sizeof(*value));
 }
 return media_ok;
}
static mediastatus webm_add_track_num(webm_tracks *tracks, uint64_t number) {
 if(!number) return media_ok;
 if(tracks->count == tracks->capacity) {
  uint64_t *numbers = grow_array(tracks->numbers, &tracks->capacity, tracks->count + 1, 8, SIZE_MAX, sizeof(*numbers));
  if(!numbers) return media_oom;
  tracks->numbers = numbers;
 }
 tracks->numbers[tracks->count++] = number;
 return media_ok;
}
static bool webm_has_prev_track(const webm_tracks *tracks, uint64_t number) {
 for(size_t index = 0; index < tracks->count; ++index) {
  if(tracks->numbers[index] == number) return true;
 }
 return false;
}
static mediastatus webm_parse_scale(webmdemux *demuxer, const ebml_element *element) {
 double value = 0.0;
 if(element->end == element->data) return media_ok;
 mediastatus status = webm_float(demuxer, element, &value);
 if(status != media_ok) return status;
 if(!isfinite(value) || value <= 0.0) return invalid_media;
 return value == 1.0 ? media_ok : no_source;
}
mediastatus webm_parse_info(webmdemux *demuxer, const ebml_element *parent) {
 while(demuxer->position < parent->end) {
  ebml_element child = {};
  mediastatus status = webm_child(demuxer, parent->end, &child);
  if(status != media_ok) return status;
  if(child.id == UINT32_C(0x2ad7b1)) {
   uint64_t scale = webm_tick_ns;
   status = webm_int_default(demuxer, &child, &scale);
   if(status != media_ok) return status;
   if(!scale || scale > UINT64_C(1'000'000'000)) return invalid_media;
   demuxer->scale_ns = scale;
  } else if(child.id == UINT32_C(0x4489)) {
   status = webm_float(demuxer, &child, &demuxer->duration_ticks);
   if(status != media_ok) return status;
  }
  status = webm_cursor_seek(demuxer, child.end);
  if(status != media_ok) return status;
 }
 return media_ok;
}
static mediastatus webm_parse_track(webmdemux *demuxer, const ebml_element *entry, webm_tracks *tracks, mediainfo *info) {
 uint64_t number = 0;
 uint64_t type = 0;
 uint64_t delay_ns = 0;
 uint64_t preroll_ns = 0;
 const struct {
  uint32_t id;
  unsigned seen;
  uint64_t *value;
 } integers[] = {{0xd7, 0, &number}, {0x83, 0, &type}, {0x56aa, 16, &delay_ns}, {0x56bb, 32, &preroll_ns}};
 uint8_t private_data[32];
 unsigned seen = 0;
 size_t private_size = 0;
 char codec[128] = {};
 size_t codec_size = 0;
 bool enabled = true;
 bool encoded = false;
 bool lacing = true;
 mediastatus status = media_ok;
 const bool selected = demuxer->track != 0;
 while(demuxer->position < entry->end) {
  ebml_element child = {};
  status = webm_child(demuxer, entry->end, &child);
  if(status != media_ok) return status;
  const uint32_t id = selected && child.id != 0xd7 && child.id != 0x23314f ? 0 : child.id;
  size_t i = 0;
  while(i < _Countof(integers) && integers[i].id != id) ++i;
  if(i < _Countof(integers)) {
   seen |= integers[i].seen;
   status = webm_int(demuxer, &child, integers[i].value);
   if(status == media_ok && i == 0 && selected && number == demuxer->track) return invalid_media;
  }
  switch(i < _Countof(integers) ? 0 : id) {
  case UINT32_C(0x86):
   if(child.end - child.data > sizeof(codec)) return invalid_media;
   codec_size = (size_t)(child.end - child.data);
   status = webm_cursor_read(demuxer, (uint8_t *)codec, codec_size, child.end);
   break;
  case UINT32_C(0x63a2):
   private_size = (size_t)(child.end - child.data);
   if(private_size > sizeof(private_data)) private_size = sizeof(private_data);
   status = webm_cursor_read(demuxer, private_data, private_size, child.end);
   break;
  case UINT32_C(0xb9):
  case UINT32_C(0x9c): {
   const bool enabled_field = id == UINT32_C(0xb9);
   uint64_t flag = 1;
   status = webm_int_default(demuxer, &child, &flag);
   if(status != media_ok) return status;
   *(enabled_field ? &enabled : &lacing) = flag != 0;
   break;
  }
  case UINT32_C(0x23314f): status = webm_parse_scale(demuxer, &child); break;
  case UINT32_C(0x6d80): encoded = true; break;
  }
  if(status != media_ok) return status;
  status = webm_cursor_seek(demuxer, child.end);
  if(status != media_ok) return status;
 }
 if(selected) return media_ok;
 uint16_t preskip;
 if(!enabled || type != 2 || encoded || !number || codec_size != 6 || memcmp(codec, "A_OPUS", 6) || !parse_opus_head(private_data, private_size, info, &preskip))
  return webm_add_track_num(tracks, number);
 if(webm_has_prev_track(tracks, number)) return invalid_media;
 demuxer->track = number;
 demuxer->lacing = lacing;
 demuxer->streams = info->opus_streams;
 demuxer->codec_delay_ns = delay_ns;
 if(seen & 16u) status = webm_ns_to_samples(delay_ns, &demuxer->delay);
 else demuxer->delay = preskip;
 if(status == media_ok && (seen & 32u)) status = webm_ns_to_samples(preroll_ns, &demuxer->preroll);
 return status;
}
mediastatus webm_parse_tracks(webmdemux *demuxer, const ebml_element *parent, webm_tracks *tracks, mediainfo *info) {
 while(demuxer->position < parent->end) {
  ebml_element entry = {};
  mediastatus status = webm_child(demuxer, parent->end, &entry);
  if(status != media_ok) return status;
  if(entry.id == UINT32_C(0xae)) {
   status = webm_parse_track(demuxer, &entry, tracks, info);
   if(status != media_ok) return status;
  }
  status = webm_cursor_seek(demuxer, entry.end);
  if(status != media_ok) return status;
 }
 return media_ok;
}
