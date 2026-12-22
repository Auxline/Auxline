// SPDX-License-Identifier: Apache-2.0
#include "mp4.h"
#include "bytes.h"
#include "lc.h"
#include <stddefer.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdint.h>
typedef struct {
 uint32_t type;
 uint64_t size;
 uint8_t header_size;
} mp4_box_header;
typedef struct mp4_aac_desc {
 uint32_t sample_rate;
 uint32_t channels;
 uint8_t config[64];
 size_t config_size;
} mp4_aac_desc;
enum { mp4aac_desc_ok = 0, aacbad = 1, mp4_bad_aac = 2 };
typedef struct {
 const uint8_t *data;
 size_t size;
} mp4_bytes;
static int mp4_uint(mp4_bytes bytes, size_t offset, unsigned width, uint64_t *value) {
 *value = 0;
 if(offset > bytes.size || width > bytes.size - offset) return 0;
 *value = read_be(bytes.data + offset, width);
 return 1;
}
static int mp4_box_decode(const uint8_t *bytes, size_t has_header, uint64_t total_available, mp4_box_header *result) {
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
static bool mp4_next_box(mp4_bytes bytes, size_t *offset, mp4_box_header *box, mp4_bytes *payload) {
 const size_t available = bytes.size - *offset;
 const uint8_t *start = bytes.data + *offset;
 if(!mp4_box_decode(start, available, available, box)) return false;
 *payload = (mp4_bytes){start + box->header_size, (size_t)box->size - box->header_size};
 *offset += (size_t)box->size;
 return true;
}
static int mp4_find_desc(mp4_bytes parent, uint8_t tag, mp4_bytes *descriptor) {
 *descriptor = (mp4_bytes){};
 const uint8_t *bytes = parent.data;
 const size_t length = parent.size;
 size_t position = 0;
 while(position < length) {
  if(length - position < 2) return mp4_bad_aac;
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
 return descriptor->data ? mp4aac_desc_ok : aacbad;
}
static int mp4_child_view(mp4_bytes parent, uint32_t type, mp4_bytes *child) {
 *child = (mp4_bytes){};
 size_t offset = 0;
 int found = 0;
 while(offset < parent.size) {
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
 uint64_t count = 0;
 while(offset < entries.size) {
  mp4_box_header box;
  mp4_bytes payload;
  if(!mp4_next_box(entries, &offset, &box, &payload)) return mp4_bad_aac;
  ++count;
  if(count == reference) {
   uint64_t flags = 0;
   if(box.type != UINT32_C(0x75726c20) || payload.size != 4 || !mp4_uint(payload, 0, 4, &flags) || flags != 1) return aacbad;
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
  if(!mp4_uint(es, offset, 1, &url_length)) return mp4_bad_aac;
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
 if(decoder.size < 13 || decoder.data[0] != 0x40 || (decoder.data[1] >> 2) != 5) return aacbad;
 const mp4_bytes specific = {decoder.data + 13, decoder.size - 13};
 return mp4_find_desc(specific, 5, config);
}
static int mp4_aac_decode(const uint8_t *stsd, size_t stsd_size, const uint8_t *minf, size_t minf_size, mp4_aac_desc *result) {
 *result = (typeof(*result)){};
 const mp4_bytes description = {stsd, stsd_size};
 const mp4_bytes media_info = {minf, minf_size};
 uint64_t version = 0;
 uint64_t entry_count = 0;
 if(!mp4_uint(description, 0, 1, &version) || !mp4_uint(description, 4, 4, &entry_count)) return mp4_bad_aac;
 if(version || entry_count != 1) return aacbad;
 const mp4_bytes entries = {description.data + 8, description.size - 8};
 mp4_box_header entry = {};
 if(!mp4_box_decode(entries.data, entries.size, entries.size, &entry)) return mp4_bad_aac;
 if(entry.type != UINT32_C(0x6d703461) || entry.size != entries.size) return aacbad;
 const mp4_bytes audio = {entries.data + entry.header_size, entries.size - entry.header_size};
 uint64_t reserved = 0;
 uint64_t reference = 0;
 if(audio.size < 28 || !mp4_uint(audio, 8, 2, &reserved) || reserved) return aacbad;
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
 if((bits >> 11) != 2 || index >= _Countof(aac_sample_rates) || aac_sample_rates[index] < 8000 || (channels != 1 && channels != 2 && channels != 6) || (bits & 7)) return aacbad;
 result->sample_rate = aac_sample_rates[index];
 result->channels = channels;
 result->config_size = config.size;
 memcpy(result->config, config.data, config.size);
 return mp4aac_desc_ok;
}
#define mp4_tag(a, b, c, d) ((((uint32_t)(uint8_t)(a)) << 24) | (((uint32_t)(uint8_t)(b)) << 16) | (((uint32_t)(uint8_t)(c)) << 8) | ((uint32_t)(uint8_t)(d)))
typedef struct mp4_box {
 uint32_t type;
 uint64_t data;
 uint64_t end;
} mp4_box;
static bool mp4_find(mp4_bytes parent, uint32_t type, mp4_bytes *child) { return mp4_child_view(parent, type, child) == 1; }
static bool versioned_u32(mp4_bytes box, uint32_t *out) {
 uint64_t version, value;
 if(!mp4_uint(box, 0, 1, &version) || version > 1 || !mp4_uint(box, version ? 20 : 12, 4, &value) || !value) return false;
 *out = (uint32_t)value;
 return true;
}
static mediastatus audio_boxes(mp4_bytes trak, mp4_bytes *mdia, mp4_bytes *minf, mp4_bytes *stbl, bool *audio) {
 mp4_bytes hdlr;
 uint64_t handler;
 if(!mp4_find(trak, mp4_tag('m', 'd', 'i', 'a'), mdia) || !mp4_find(*mdia, mp4_tag('h', 'd', 'l', 'r'), &hdlr) || !mp4_uint(hdlr, 8, 4, &handler)) return invalid_media;
 *audio = handler == mp4_tag('s', 'o', 'u', 'n');
 if(*audio && (!mp4_find(*mdia, mp4_tag('m', 'i', 'n', 'f'), minf) || !mp4_find(*minf, mp4_tag('s', 't', 'b', 'l'), stbl))) return invalid_media;
 return media_ok;
}
static mediastatus mp4_read_top(const media_input *io, uint64_t start, uint64_t file_size, mp4_box *box) {
 uint8_t header[16] = {};
 size_t has_header = 8;
 mp4_box_header decoded = {};
 if(start > file_size || file_size - start < 8) return invalid_media;
 mediastatus status = io_media_status(view_read_exact(io, header, 8));
 if(status != media_ok) return status;
 if(read_be32(header) == 1) {
  if(file_size - start < 16) return invalid_media;
  status = io_media_status(view_read_exact(io, header + 8, 8));
  if(status != media_ok) return status;
  has_header = 16;
 }
 if(!mp4_box_decode(header, has_header, file_size - start, &decoded)) return invalid_media;
 uint64_t after_header = 0;
 status = io_media_status(io_view_tell(io, &after_header));
 if(status != media_ok) return status;
 if(after_header != start + decoded.header_size) return invalid_media;
 box->type = decoded.type;
 box->data = start + decoded.header_size;
 box->end = start + decoded.size;
 return media_ok;
}
static mediastatus mp4_read_desc(mp4_bytes stsd, mp4_bytes minf, mp4_index *index) {
 mp4_aac_desc description = {};
 const int status = mp4_aac_decode(stsd.data, stsd.size, minf.data, minf.size, &description);
 if(status == aacbad) return no_source;
 if(status != mp4aac_desc_ok || description.config_size > sizeof(index->config)) return invalid_media;
 index->sample_rate = description.sample_rate;
 index->channels = description.channels;
 index->config_size = description.config_size;
 memcpy(index->config, description.config, description.config_size);
 return media_ok;
}
void mp4_index_clear(mp4_index *index) {
 free(index->samples);
 *index = (mp4_index){};
}
static mediastatus mp4_read_track(mp4_bytes moov, mp4_index *index, mp4_track *config) {
 mp4_bytes trak, tkhd, mdia, mdhd, minf, stbl, stsd, mvex, trex, edts, elst;
 uint64_t version, handler, description, duration, sample_size;
 uint32_t track_id, rate;
 bool audio;
 if(!mp4_find(moov, mp4_tag('t', 'r', 'a', 'k'), &trak) || !mp4_find(trak, mp4_tag('t', 'k', 'h', 'd'), &tkhd) || !versioned_u32(tkhd, &track_id) ||
    audio_boxes(trak, &mdia, &minf, &stbl, &audio) != media_ok || !audio || !mp4_find(mdia, mp4_tag('m', 'd', 'h', 'd'), &mdhd) || !versioned_u32(mdhd, &rate) ||
    !mp4_find(stbl, mp4_tag('s', 't', 's', 'd'), &stsd) || !mp4_find(moov, mp4_tag('m', 'v', 'e', 'x'), &mvex) || !mp4_find(mvex, mp4_tag('t', 'r', 'e', 'x'), &trex) ||
    trex.size != 24 || !mp4_uint(trex, 0, 4, &version) || version || !mp4_uint(trex, 4, 4, &handler) || handler != track_id || !mp4_uint(trex, 8, 4, &description) ||
    description != 1 || !mp4_uint(trex, 12, 4, &duration) || !mp4_uint(trex, 16, 4, &sample_size))
  return no_source;
 const int found = mp4_child_view(trak, mp4_tag('e', 'd', 't', 's'), &edts);
 if(found < 0) return invalid_media;
 if(found) {
  uint64_t count, media_time, edit_rate;
  if(!mp4_find(edts, mp4_tag('e', 'l', 's', 't'), &elst) || !mp4_uint(elst, 0, 4, &version) || version > 0x01000000 || (version && version != 0x01000000) ||
     !mp4_uint(elst, 4, 4, &count) || count != 1 || !mp4_uint(elst, version ? 16 : 12, version ? 8 : 4, &media_time) || media_time > UINT32_MAX ||
     !mp4_uint(elst, version ? 24 : 16, 4, &edit_rate) || edit_rate != 0x00010000)
   return no_source;
  index->start = media_time;
 }
 mediastatus status = mp4_read_desc(stsd, minf, index);
 if(status != media_ok) return status;
 if(rate != index->sample_rate) return no_source;
 *config = (mp4_track){track_id, (uint32_t)duration, (uint32_t)sample_size};
 return media_ok;
}
mediastatus mp4_fragment_init(const uint8_t *data, size_t size, mp4_index *index, mp4_track *config) {
 mp4_bytes moov;
 return mp4_find((mp4_bytes){data, size}, mp4_tag('m', 'o', 'o', 'v'), &moov) ? mp4_read_track(moov, index, config) : no_source;
}
static mediastatus mp4_read_sidx(const media_input *io, const mp4_box *box, uint64_t file_size, mp4_bytes moov, mp4_index *index, mp4_fragments *fragments) {
 const size_t size = (size_t)(box->end - box->data);
 uint8_t *data = malloc(size);
 if(!data) return media_oom;
 defer free(data);
 mediastatus status = io_media_status(view_read_exact(io, data, size));
 if(status != media_ok) return status;
 status = mp4_read_track(moov, index, &fragments->config);
 if(status != media_ok) return status;
 const mp4_bytes sidx = {data, size};
 uint64_t version, rate, gap, count;
 if(!mp4_uint(sidx, 0, 1, &version) || version > 1) return no_source;
 const unsigned width = version ? 8 : 4;
 size_t pos = 12 + 2U * width;
 if(!mp4_uint(sidx, 8, 4, &rate) || !mp4_uint(sidx, 12 + width, width, &gap) || !mp4_uint(sidx, pos + 2, 2, &count) || !count) return invalid_media;
 if(rate != index->sample_rate) return no_source;
 pos += 4;
 uint64_t *ends = malloc((2U * (size_t)count + 1U) * sizeof(*ends));
 if(!ends) return media_oom;
 defer free(ends);
 uint64_t *offsets = ends + count, end = index->start;
 if(ckd_add(&offsets[0], box->end, gap) || offsets[0] > file_size) return invalid_media;
 for(size_t i = 0; i < (size_t)count; ++i, pos += 12) {
  uint64_t bytes, duration;
  if(!mp4_uint(sidx, pos, 4, &bytes) || !mp4_uint(sidx, pos + 4, 4, &duration) || !duration || bytes > file_size - offsets[i]) return invalid_media;
  end += duration;
  if(i + 1U < count && end % 1024U) return no_source;
  ends[i] = end;
  offsets[i + 1U] = offsets[i] + bytes;
 }
 fragments->ends = ends;
 fragments->offsets = offsets;
 fragments->count = (size_t)count;
 ends = nullptr;
 return media_ok;
}
mediastatus mp4_index_read(const media_input *io, uint64_t file_size, mp4_index *index, mp4_fragments *fragments) {
 uint8_t *moov = nullptr;
 size_t moov_size = 0;
 uint64_t position = 0;
 defer free(moov);
 for(;;) {
  mp4_box box = {};
  mediastatus status = io_media_status(io_view_seek(io, position));
  if(status != media_ok) return status;
  status = mp4_read_top(io, position, file_size, &box);
  if(status != media_ok) return status;
  if(box.type == mp4_tag('m', 'o', 'o', 'v')) {
   if(moov) return invalid_media;
   moov_size = (size_t)(box.end - box.data);
   moov = malloc(moov_size);
   if(!moov) return media_oom;
   status = io_media_status(view_read_exact(io, moov, moov_size));
   if(status != media_ok) return status;
  } else if(box.type == mp4_tag('s', 'i', 'd', 'x') && moov) {
   return mp4_read_sidx(io, &box, file_size, (mp4_bytes){moov, moov_size}, index, fragments);
  } else if(box.type == mp4_tag('m', 'd', 'a', 't') || box.type == mp4_tag('m', 'o', 'o', 'f')) {
   return no_source;
  }
  position = box.end;
 }
}
static bool next_u32(mp4_bytes bytes, size_t *pos, uint64_t *out) {
 if(!mp4_uint(bytes, *pos, 4, out)) return false;
 *pos += 4;
 return true;
}
mediastatus mp4_fragment_index(const uint8_t *data, size_t size, const mp4_track *config, uint64_t expected_start, uint64_t expected_length, mp4_index *index) {
 mp4_bytes bytes = {data, size}, moof = {}, mdat = {}, traf = {}, tfhd = {}, tfdt = {}, trun = {};
 uint64_t flags, track, value, duration, sample_size, decode_time, count, offset, end;
 size_t pos = 0, moof_start = 0;
 if(!expected_length || ckd_add(&end, expected_start, expected_length)) return invalid_argument;
 while(pos < size) {
  const size_t start = pos;
  mp4_box_header box;
  mp4_bytes payload;
  if(!mp4_next_box(bytes, &pos, &box, &payload)) return invalid_media;
  if(box.type == mp4_tag('m', 'o', 'o', 'f')) {
   if(moof.data) return no_source;
   moof_start = start;
   moof = payload;
  } else if(box.type == mp4_tag('m', 'd', 'a', 't')) {
   if(mdat.data) return no_source;
   mdat = payload;
  }
 }
 if(!moof.data || !mdat.data || !mp4_find(moof, mp4_tag('t', 'r', 'a', 'f'), &traf) || !mp4_find(traf, mp4_tag('t', 'f', 'h', 'd'), &tfhd) ||
    !mp4_find(traf, mp4_tag('t', 'f', 'd', 't'), &tfdt) || !mp4_find(traf, mp4_tag('t', 'r', 'u', 'n'), &trun) || !mp4_uint(tfhd, 0, 4, &flags) || (flags & ~UINT64_C(0x02003a)) ||
    !(flags & UINT64_C(0x020000)) || !mp4_uint(tfhd, 4, 4, &track) || track != config->track_id)
  return no_source;
 pos = 8;
 duration = config->default_duration;
 sample_size = config->default_size;
 if((flags & 2U) && (!next_u32(tfhd, &pos, &value) || value != 1)) return no_source;
 if(((flags & 8U) && !next_u32(tfhd, &pos, &duration)) || ((flags & 16U) && !next_u32(tfhd, &pos, &sample_size))) return invalid_media;
 if(flags & 32U) pos += 4;
 if(pos != tfhd.size || !mp4_uint(tfdt, 0, 4, &value) || (value && value != 0x01000000) || tfdt.size != (value ? 12 : 8) || !mp4_uint(tfdt, 4, value ? 8 : 4, &decode_time) ||
    decode_time != expected_start || !mp4_uint(trun, 0, 4, &flags) || (flags & ~UINT64_C(0x000705)) || !(flags & 1U) || !mp4_uint(trun, 4, 4, &count) || !count ||
    !mp4_uint(trun, 8, 4, &offset) || offset > INT32_MAX || ckd_add(&offset, offset, moof_start))
  return invalid_media;
 const uint64_t media_start = (uint64_t)(mdat.data - data);
 const uint64_t media_end = media_start + mdat.size;
 if(offset < media_start || offset > media_end) return invalid_media;
 pos = (flags & 4U) ? 16 : 12;
 const size_t stride = ((flags & 0x100U) ? 4 : 0) + ((flags & 0x200U) ? 4 : 0) + ((flags & 0x400U) ? 4 : 0);
 if(pos > trun.size || count * stride != trun.size - pos) return invalid_media;
 mp4_sample *samples = malloc((size_t)count * sizeof(*samples));
 if(!samples) return media_oom;
 defer free(samples);
 for(size_t i = 0; i < (size_t)count; ++i) {
  uint64_t d = duration, n = sample_size;
  if(((flags & 0x100U) && !next_u32(trun, &pos, &d)) || ((flags & 0x200U) && !next_u32(trun, &pos, &n))) return invalid_media;
  if(flags & 0x400U) pos += 4;
  if(!n || n > media_end - offset || !d || d > 1024 || (i + 1U < count && d != 1024)) return invalid_media;
  samples[i] = (mp4_sample){offset, (uint32_t)n};
  offset += n;
  decode_time += d;
 }
 if(decode_time < end) return invalid_media;
 free(index->samples);
 index->samples = samples;
 samples = nullptr;
 index->sample_count = (size_t)count;
 index->sample_capacity = (size_t)count;
 index->start = expected_start;
 index->length = expected_length;
 return media_ok;
}
