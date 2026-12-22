// SPDX-License-Identifier: Apache-2.0
#include "mp4-audio-index.h"
#include <stddefer.h>
#include "mp4-box.h"
#include "byte-order.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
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
static mediastatus mp4_read_desc(mp4_bytes stsd, mp4_bytes minf, mp4_audio_index *index) {
 mp4_aac_desc description = {};
 const int status = mp4_aac_decode(stsd.data, stsd.size, minf.data, minf.size, &description);
 if(status == mp4_aac_unsupported) return no_source;
 if(status != mp4aac_desc_ok || description.config_size > sizeof(index->config)) return invalid_media;
 index->sample_rate = description.sample_rate;
 index->channels = description.channels;
 index->config_size = description.config_size;
 memcpy(index->config, description.config, description.config_size);
 return media_ok;
}
void mp4_idx_clear(mp4_audio_index *index) {
 free(index->samples);
 *index = (mp4_audio_index){};
}
static mediastatus mp4_read_track(mp4_bytes moov, mp4_audio_index *index, mp4_fragment_config *config) {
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
 *config = (mp4_fragment_config){track_id, (uint32_t)duration, (uint32_t)sample_size};
 return media_ok;
}
mediastatus mp4_fragment_init(const uint8_t *data, size_t size, mp4_audio_index *index, mp4_fragment_config *config) {
 mp4_bytes moov;
 return mp4_find((mp4_bytes){data, size}, mp4_tag('m', 'o', 'o', 'v'), &moov) ? mp4_read_track(moov, index, config) : no_source;
}
static mediastatus mp4_read_sidx(const media_input *io, const mp4_box *box, uint64_t file_size, mp4_bytes moov, mp4_audio_index *index, mp4_fragments *fragments) {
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
mediastatus mp4_idx_read(const media_input *io, uint64_t file_size, mp4_audio_index *index, mp4_fragments *fragments) {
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
mediastatus mp4_fragment_index(const uint8_t *data, size_t size, const mp4_fragment_config *config, uint64_t expected_start, uint64_t expected_length, mp4_audio_index *index) {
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
