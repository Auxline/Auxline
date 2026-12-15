// SPDX-License-Identifier: Apache-2.0
#include "byte-order.h"
#include "mp4-box.h"
#include "aac-lc.h"
#include <string.h>
int mp4_uint(mp4_bytes bytes, size_t offset, unsigned width, uint64_t *value) {
 *value = 0;
 if(width > 8 || offset > bytes.size || width > bytes.size - offset) return 0;
 if(width) *value = read_be(bytes.data + offset, width);
 return 1;
}
int mp4_box_decode(const uint8_t *bytes, size_t has_header, uint64_t total_available, mp4_box_header *result) {
 *result = (typeof(*result)){};
 if(total_available < 8 || has_header < 8 || (uint64_t)has_header > total_available) return 0;
 uint64_t size = read_be32(bytes);
 uint8_t header_size = 8;
 if(size == 1) {
  if(has_header < 16) return 0;
  size = read_be(bytes + 8, 8);
  header_size = 16;
 } else if(!size) {
  size = total_available;
 }
 if(size < header_size || size > total_available) return 0;
 result->type = read_be32(bytes + 4);
 result->size = size;
 result->header_size = header_size;
 return 1;
}
static int mp4_find_desc(mp4_bytes parent, uint8_t tag, mp4_bytes *descriptor) {
 *descriptor = (mp4_bytes){};
 const uint8_t *bytes = parent.data;
 const size_t length = parent.size;
 if(length && !bytes) return mp4_bad_aac;
 size_t position = 0;
 unsigned count = 0;
 while(position < length) {
  if(count++ >= 256 || length - position < 2) return mp4_bad_aac;
  const uint8_t type = bytes[position++];
  uint32_t descriptor_length = 0;
  int terminated = 0;
  for(unsigned i = 0; i < 4; ++i) {
   if(position >= length) return mp4_bad_aac;
   const uint8_t value = bytes[position++];
   descriptor_length = (descriptor_length << 7) | (value & UINT8_C(0x7f));
   if(!(value & UINT8_C(0x80))) {
    terminated = 1;
    break;
   }
  }
  if(!terminated || descriptor_length > length - position) return mp4_bad_aac;
  if(type == tag) {
   if(descriptor->data) return mp4_bad_aac;
   *descriptor = (mp4_bytes){bytes + position, descriptor_length};
  }
  position += descriptor_length;
 }
 return descriptor->data ? mp4aac_desc_ok : mp4_aac_unsupported;
}
int mp4_edits_decode(const uint8_t *bytes, size_t length, uint32_t movie_rate, uint32_t audio_rate, uint64_t current_length, uint64_t timeline_limit, uint64_t *sample_start,
                     uint64_t *sample_length) {
 *sample_start = 0;
 *sample_length = 0;
 if(!movie_rate || !audio_rate) return mp4_edits_invalid;
 uint64_t version = 0;
 uint64_t entries = 0;
 if(!mp4_uint((mp4_bytes){bytes, length}, 0, 1, &version) || !mp4_uint((mp4_bytes){bytes, length}, 4, 4, &entries)) return mp4_edits_invalid;
 if(version > 1) return mp4_edits_unsupported;
 const unsigned width = version == 0 ? 4 : 8;
 if(!entries) {
  if(length != 8) return mp4_edits_invalid;
  *sample_start = 0;
  *sample_length = current_length;
  return 0;
 }
 const size_t edit_size = width * 2U + 4U;
 if(entries > 2 || length != 8U + entries * edit_size) return mp4_edits_unsupported;
 if(entries == 2) {
  uint64_t dwell_start = 0;
  if(!mp4_uint((mp4_bytes){bytes, length}, 8 + width, width, &dwell_start) || dwell_start != (width == 4 ? UINT64_C(0xFFFFFFFF) : UINT64_MAX)) return mp4_edits_unsupported;
 }
 const size_t entry_offset = 8U + (size_t)(entries - 1U) * edit_size;
 uint64_t media_rate = 0;
 uint64_t media_duration = 0;
 uint64_t media_start = 0;
 if(!mp4_uint((mp4_bytes){bytes, length}, entry_offset + width * 2, 4, &media_rate) || !mp4_uint((mp4_bytes){bytes, length}, entry_offset, width, &media_duration) ||
    !mp4_uint((mp4_bytes){bytes, length}, entry_offset + width, width, &media_start))
  return mp4_edits_invalid;
 if(media_rate != UINT32_C(0x00010000)) return mp4_edits_unsupported;
 if(media_start >= current_length || !media_duration || media_duration > timeline_limit || media_duration > (UINT64_MAX - movie_rate / 2) / audio_rate) return mp4_edits_invalid;
 const uint64_t samples = (media_duration * audio_rate + movie_rate / 2) / movie_rate;
 const uint64_t available = current_length - media_start;
 const uint64_t clipped = samples < available ? samples : available;
 if(!clipped) return mp4_edits_invalid;
 *sample_start = media_start;
 *sample_length = clipped;
 return 0;
}
int mp4_child_view(mp4_bytes parent, uint32_t type, mp4_bytes *child) {
 *child = (mp4_bytes){};
 if(parent.size && !parent.data) return -1;
 size_t offset = 0;
 size_t budget = 100'000;
 int found = 0;
 while(offset < parent.size) {
  if(budget-- == 0) return -1;
  mp4_box_header box;
  mp4_bytes payload;
  if(!mp4_next_box(parent, &offset, &box, &payload)) return -1;
  if(box.type == type) {
   if(found) return -1;
   *child = payload;
   found = 1;
  }
 }
 return found;
}
static int mp4_check_dref(mp4_bytes minf, uint64_t reference) {
 mp4_bytes dinf = {};
 mp4_bytes dref = {};
 if(mp4_child_view(minf, UINT32_C(0x64696e66), &dinf) != 1 || mp4_child_view(dinf, UINT32_C(0x64726566), &dref) != 1) return mp4_bad_aac;
 uint64_t version = 0;
 uint64_t declared = 0;
 if(dref.size < 8 || !mp4_uint(dref, 0, 1, &version) || version || !mp4_uint(dref, 4, 4, &declared) || !reference || reference > declared) return mp4_bad_aac;
 const mp4_bytes entries = {dref.data + 8, dref.size - 8};
 size_t offset = 0;
 size_t budget = 100'000;
 uint64_t count = 0;
 while(offset < entries.size) {
  if(budget-- == 0) return mp4_bad_aac;
  mp4_box_header box;
  mp4_bytes payload;
  if(!mp4_next_box(entries, &offset, &box, &payload)) return mp4_bad_aac;
  ++count;
  if(count == reference) {
   uint64_t flags = 0;
   if(box.type != UINT32_C(0x75726c20) || payload.size != 4 || !mp4_uint(payload, 0, 4, &flags) || flags != 1) return mp4_aac_unsupported;
  }
 }
 if(count != declared) return mp4_bad_aac;
 return mp4aac_desc_ok;
}
static int mp4_aac_config(mp4_bytes esds, mp4_bytes *config) {
 uint64_t version = 0;
 if(esds.size < 4 || !mp4_uint(esds, 0, 1, &version) || version) return mp4_bad_aac;
 const mp4_bytes descriptors = {esds.data + 4, esds.size - 4};
 mp4_bytes es = {};
 int status = mp4_find_desc(descriptors, 3, &es);
 if(status != mp4aac_desc_ok) return status;
 uint64_t flags = 0;
 if(!mp4_uint(es, 2, 1, &flags)) return mp4_bad_aac;
 size_t offset = 3;
 if(flags & 0x80) {
  if(offset > es.size || es.size - offset < 2) return mp4_bad_aac;
  offset += 2;
 }
 if(flags & 0x40) {
  uint64_t url_length = 0;
  if(!mp4_uint(es, offset, 1, &url_length) || url_length > SIZE_MAX - offset - 1) return mp4_bad_aac;
  offset += 1 + (size_t)url_length;
 }
 if(flags & 0x20) {
  if(offset > es.size || es.size - offset < 2) return mp4_bad_aac;
  offset += 2;
 }
 if(offset > es.size) return mp4_bad_aac;
 const mp4_bytes decoder_descs = {es.data + offset, es.size - offset};
 mp4_bytes decoder = {};
 status = mp4_find_desc(decoder_descs, 4, &decoder);
 if(status != mp4aac_desc_ok) return status;
 if(decoder.size < 13 || decoder.data[0] != 0x40 || (decoder.data[1] >> 2) != 5) return mp4_aac_unsupported;
 const mp4_bytes specific = {decoder.data + 13, decoder.size - 13};
 return mp4_find_desc(specific, 5, config);
}
int mp4_aac_decode(const uint8_t *stsd, size_t stsd_size, const uint8_t *minf, size_t minf_size, mp4_aac_desc *result) {
 *result = (typeof(*result)){};
 const mp4_bytes description = {stsd, stsd_size};
 const mp4_bytes media_info = {minf, minf_size};
 uint64_t version = 0;
 uint64_t entry_count = 0;
 if(!mp4_uint(description, 0, 1, &version) || !mp4_uint(description, 4, 4, &entry_count)) return mp4_bad_aac;
 if(version || entry_count != 1) return mp4_aac_unsupported;
 const mp4_bytes entries = {description.data + 8, description.size - 8};
 mp4_box_header entry = {};
 if(!mp4_box_decode(entries.data, entries.size, entries.size, &entry)) return mp4_bad_aac;
 if(entry.type != UINT32_C(0x6d703461) || entry.size != entries.size) return mp4_aac_unsupported;
 const mp4_bytes audio = {entries.data + entry.header_size, entries.size - entry.header_size};
 uint64_t reserved = 0;
 uint64_t reference = 0;
 if(audio.size < 28 || !mp4_uint(audio, 8, 2, &reserved) || reserved) return mp4_aac_unsupported;
 if(!mp4_uint(audio, 6, 2, &reference)) return mp4_bad_aac;
 int status = mp4_check_dref(media_info, reference);
 if(status != mp4aac_desc_ok) return status;
 const mp4_bytes audio_children = {audio.data + 28, audio.size - 28};
 mp4_bytes esds = {};
 status = mp4_child_view(audio_children, UINT32_C(0x65736473), &esds);
 if(status != 1) return mp4_bad_aac;
 mp4_bytes config = {};
 status = mp4_aac_config(esds, &config);
 if(status != mp4aac_desc_ok) return status;
 if(config.size < 2 || config.size > sizeof(result->config)) return mp4_bad_aac;
 uint64_t bits = 0;
 if(!mp4_uint(config, 0, 2, &bits)) return mp4_bad_aac;
 const unsigned index = (unsigned)((bits >> 7) & 15);
 const unsigned channels = (unsigned)((bits >> 3) & 15);
 if(config.size != 2) {
  uint64_t extension = 0;
  if(config.size != 5 || !mp4_uint(config, 2, 3, &extension) || extension != ((0x2b7U << 13U) | (5U << 8U))) return mp4_aac_unsupported;
 }
 if((bits >> 11) != 2 || index >= _Countof(aac_sample_rates) || aac_sample_rates[index] < 8000 || (channels != 1 && channels != 2 && channels != 6) || (bits & 7))
  return mp4_aac_unsupported;
 result->sample_rate = aac_sample_rates[index];
 result->channels = channels;
 result->config_size = config.size;
 memcpy(result->config, config.data, config.size);
 return mp4aac_desc_ok;
}
