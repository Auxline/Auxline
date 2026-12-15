// SPDX-License-Identifier: Apache-2.0
#include "webm-state.h"
#include <stddefer.h>
#include "opus-header.h"
#include "grow.h"
#include <stdlib.h>
#include <string.h>
static mediastatus webm_float(WebmDemuxer *demuxer, const ebml_element *element, double *value) {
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
  double result = 0.0;
  memcpy(&result, &bits, sizeof(result));
  *value = result;
 }
 return media_ok;
}
static mediastatus webm_add_track_num(WebmDemuxer *demuxer, uint64_t number) {
 if(!number) return media_ok;
 if(demuxer->prev_track_count >= track_nodes_max) return no_source;
 if(demuxer->prev_track_count == demuxer->prev_track_cap) {
  uint64_t *numbers = grow_array(demuxer->prev_track_nums, &demuxer->prev_track_cap, demuxer->prev_track_count + 1, 8, track_nodes_max, sizeof(*numbers));
  if(!numbers) return media_oom;
  demuxer->prev_track_nums = numbers;
 }
 demuxer->prev_track_nums[demuxer->prev_track_count++] = number;
 return media_ok;
}
static bool webm_has_prev_track(const WebmDemuxer *demuxer, uint64_t number) {
 for(size_t index = 0; index < demuxer->prev_track_count; ++index) {
  if(demuxer->prev_track_nums[index] == number) return true;
 }
 return false;
}
static mediastatus webm_parse_scale(WebmDemuxer *demuxer, const ebml_element *element) {
 double value = 0.0;
 if(element->end == element->data) return media_ok;
 mediastatus status = webm_float(demuxer, element, &value);
 if(status != media_ok) return status;
 if(!isfinite(value) || value <= 0.0) return invalid_media;
 return demuxer->is_webm && value == 1.0 ? media_ok : no_source;
}
mediastatus webm_parse_info(WebmDemuxer *demuxer, const ebml_element *parent) {
 int scale_seen = 0;
 int duration_seen = 0;
 size_t budget = track_nodes_max;
 if(parent->unknown) return invalid_media;
 while(demuxer->position < parent->end) {
  if(!budget) return invalid_media;
  --budget;
  ebml_element child = {};
  mediastatus status = webm_element(demuxer, parent->end, &child);
  if(status != media_ok) return status;
  if(child.unknown) return invalid_media;
  if(child.id == UINT32_C(0x2ad7b1)) {
   uint64_t scale = 0;
   if(scale_seen) return invalid_media;
   scale_seen = 1;
   status = webm_int_default(demuxer, &child, UINT64_C(1'000'000), &scale);
   if(status != media_ok) return status;
   if(!scale || scale > UINT64_C(1'000'000'000)) return invalid_media;
   demuxer->scale_ns = scale;
  } else if(child.id == UINT32_C(0x4489)) {
   double duration = 0.0;
   if(duration_seen) return invalid_media;
   duration_seen = 1;
   status = webm_float(demuxer, &child, &duration);
   if(status != media_ok) return status;
   demuxer->duration_ticks = duration;
  }
  status = webm_cursor_seek(demuxer, child.end);
  if(status != media_ok) return status;
 }
 return media_ok;
}
static mediastatus webm_track_node(WebmDemuxer *demuxer) {
 if(demuxer->meta_nodes >= track_nodes_max) return no_source;
 ++demuxer->meta_nodes;
 return media_ok;
}
static bool duplicate_field(unsigned *seen, unsigned bit) {
 const bool duplicate = (*seen & bit) != 0;
 *seen |= bit;
 return duplicate;
}
static mediastatus webm_parse_track(WebmDemuxer *demuxer, const ebml_element *entry, mediainfo *info) {
 uint64_t number = 0;
 uint64_t type = 0;
 uint64_t delay_ns = 0;
 uint64_t preroll_ns = 0;
 uint8_t *private_data = nullptr;
 size_t private_size = 0;
 char codec[128] = {};
 size_t codec_size = 0;
 bool enabled = true;
 bool encoded = false;
 bool lacing = true;
 unsigned seen = 0;
 mediastatus status = media_ok;
 const bool selected = demuxer->track != 0;
 defer free(private_data);
 while(demuxer->position < entry->end) {
  ebml_element child = {};
  status = webm_element(demuxer, entry->end, &child);
  if(status != media_ok) return status;
  if(child.unknown) goto invalid;
  status = webm_track_node(demuxer);
  if(status != media_ok) return status;
  const uint32_t id = child.id;
  switch(selected && id != UINT32_C(0xd7) && id != UINT32_C(0x23314f) ? 0 : id) {
  case UINT32_C(0xd7):
   if(duplicate_field(&seen, 1)) goto invalid;
   status = webm_int(demuxer, &child, &number);
   if(status == media_ok && selected && number == demuxer->track) goto invalid;
   break;
  case UINT32_C(0x83):
   if(duplicate_field(&seen, 2)) goto invalid;
   status = webm_int(demuxer, &child, &type);
   break;
  case UINT32_C(0x86):
   if(duplicate_field(&seen, 4) || child.end - child.data > sizeof(codec)) goto invalid;
   codec_size = (size_t)(child.end - child.data);
   status = webm_cursor_read(demuxer, (uint8_t *)codec, codec_size, child.end);
   break;
  case UINT32_C(0x63a2):
   if(duplicate_field(&seen, 8) || child.end - child.data > 65536) goto invalid;
   private_size = (size_t)(child.end - child.data);
   private_data = private_size == 0 ? nullptr : malloc(private_size);
   if(private_size && !private_data) return media_oom;
   status = webm_cursor_read(demuxer, private_data, private_size, child.end);
   break;
  case UINT32_C(0x56aa):
   if(duplicate_field(&seen, 16)) goto invalid;
   status = webm_int(demuxer, &child, &delay_ns);
   break;
  case UINT32_C(0x56bb):
   if(duplicate_field(&seen, 32)) goto invalid;
   status = webm_int(demuxer, &child, &preroll_ns);
   break;
  case UINT32_C(0xb9):
  case UINT32_C(0x9c): {
   const bool enabled_field = id == UINT32_C(0xb9);
   if(duplicate_field(&seen, enabled_field ? 512 : 128)) goto invalid;
   uint64_t flag = 0;
   status = webm_int_default(demuxer, &child, 1, &flag);
   if(status != media_ok) return status;
   if(flag > 1) goto invalid;
   *(enabled_field ? &enabled : &lacing) = flag != 0;
   break;
  }
  case UINT32_C(0x23314f):
   if(duplicate_field(&seen, 256)) goto invalid;
   status = webm_parse_scale(demuxer, &child);
   break;
  case UINT32_C(0x6d80):
   if(duplicate_field(&seen, 64)) goto invalid;
   encoded = true;
   break;
  }
  if(status != media_ok) return status;
  status = webm_cursor_seek(demuxer, child.end);
  if(status != media_ok) return status;
 }
 if(selected) return status;
 {
  mediainfo head;
  uint16_t preskip;
  const bool valid_head = parse_opus_head(private_data, private_size, &head, &preskip);
  if(!enabled || type != 2 || encoded || !number || codec_size != 6 || memcmp(codec, "A_OPUS", 6) || !valid_head) return webm_add_track_num(demuxer, number);
  if(webm_has_prev_track(demuxer, number)) return invalid_media;
  demuxer->track = number;
  demuxer->lacing = lacing;
  *info = head;
  demuxer->streams = head.opus_streams;
  demuxer->codec_delay_ns = delay_ns;
  if((seen & 16u)) status = webm_ns_to_samples(delay_ns, &demuxer->delay);
  else demuxer->delay = preskip;
  if(status == media_ok && (seen & 32u)) status = webm_ns_to_samples(preroll_ns, &demuxer->preroll);
 }
 return status;
invalid:
 return invalid_media;
}
mediastatus webm_parse_tracks(WebmDemuxer *demuxer, const ebml_element *parent, mediainfo *info) {
 if(parent->unknown) return invalid_media;
 if(parent->end - parent->data > (UINT64_C(4) * 1024U * 1024U) - demuxer->meta_bytes) return no_source;
 demuxer->meta_bytes += parent->end - parent->data;
 while(demuxer->position < parent->end) {
  ebml_element entry = {};
  mediastatus status = webm_element(demuxer, parent->end, &entry);
  if(status != media_ok) return status;
  if(entry.unknown) return invalid_media;
  status = webm_track_node(demuxer);
  if(status != media_ok) return status;
  if(entry.id == UINT32_C(0xae)) {
   status = webm_parse_track(demuxer, &entry, info);
   if(status != media_ok) return status;
  }
  status = webm_cursor_seek(demuxer, entry.end);
  if(status != media_ok) return status;
 }
 return media_ok;
}
