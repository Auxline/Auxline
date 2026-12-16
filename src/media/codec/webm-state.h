// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "cue-index.h"
#include "demux.h"
#include "ebml.h"
#include <limits.h>
#include <math.h>
static constexpr uint32_t webm_cluster_id = UINT32_C(0x1f43b675);
static constexpr uint32_t webm_cues_id = UINT32_C(0x1c53bb6b);
static constexpr size_t webm_max_block = 1024U * 1024U;
static constexpr size_t track_nodes_max = 100'000;
static constexpr uint64_t webm_tick_ns = UINT64_C(1'000'000);
typedef struct webm_queued {
 struct webm_queued *next;
 const uint8_t *data;
 size_t size;
 int64_t timestamp_samples;
 uint32_t trim_start;
 uint32_t trim_end;
 uint32_t opus_samples;
} webm_queued;
typedef struct WebmDemuxer {
 ioref io;
 uint64_t position;
 uint64_t size;
 uint64_t segment_start;
 uint64_t segment_end;
 uint64_t first_cluster;
 uint64_t track;
 uint64_t scale_ns;
 uint64_t delay;
 uint64_t codec_delay_ns;
 uint64_t preroll;
 uint64_t meta_bytes;
 unsigned max_size_len, streams;
 uint64_t *prev_track_nums;
 size_t prev_track_count;
 size_t prev_track_cap;
 size_t meta_nodes;
 double duration_ticks;
 int64_t origin_sample;
 int64_t last_pts_ns;
 uint64_t cues_offset;
 uint64_t cluster_time;
 uint64_t pending_anchor;
 uint64_t cluster_end;
 uint64_t cluster_start;
 uint64_t seen_through;
 bool is_webm;
 uint8_t *block;
 size_t block_capacity;
 observed_cue *cues;
 size_t cue_count;
 size_t cue_capacity;
 cue_index observed;
 webm_queued *pending_head;
 webm_queued *pending_tail;
 bool padding_read;
 webm_queued *pending_pad_packet;
 webm_queued *owned_pad_packet;
 webm_queued *laced_packets;
 webm_queued inline_packet;
 bool has_origin, has_cluster_ts;
 bool cluster_unknown, cues_loaded, cues_use_pts, start_pos, lacing;
} WebmDemuxer;
mediastatus webm_read_header(WebmDemuxer *d, unsigned *max_size);
mediastatus webm_cursor_seek(WebmDemuxer *demuxer, uint64_t position);
mediastatus webm_cursor_read(WebmDemuxer *demuxer, uint8_t *buffer, size_t size, uint64_t limit);
mediastatus webm_cursor_vint(WebmDemuxer *demuxer, uint64_t limit, ebml_vint *value);
mediastatus webm_element(WebmDemuxer *demuxer, uint64_t limit, ebml_element *element);
mediastatus webm_child(WebmDemuxer *demuxer, uint64_t end, size_t *budget, ebml_element *child);
mediastatus webm_int(WebmDemuxer *demuxer, const ebml_element *element, uint64_t *value);
mediastatus webm_int_default(WebmDemuxer *demuxer, const ebml_element *element, uint64_t fallback, uint64_t *value);
mediastatus webm_signed_int(WebmDemuxer *demuxer, const ebml_element *element, int64_t *value);
mediastatus webm_ns_to_samples(uint64_t nanoseconds, uint64_t *samples);
mediastatus webm_parse_info(WebmDemuxer *demuxer, const ebml_element *parent);
mediastatus webm_parse_tracks(WebmDemuxer *demuxer, const ebml_element *parent, mediainfo *info);
[[nodiscard]] observed_cue *webm_cue_anchor(WebmDemuxer *demuxer, uint64_t target);
mediastatus webm_parse_seekhead(WebmDemuxer *demuxer, const ebml_element *parent);
mediastatus webm_load_cues(WebmDemuxer *demuxer);
mediastatus webm_valid_cue(WebmDemuxer *demuxer, uint64_t cue_target_ns, uint64_t target_ns, uint64_t seen_pos, observed_cue *selected, int *found);
static inline int16_t block_relative(const uint8_t *bytes) {
 const uint16_t bits = (uint16_t)(((uint16_t)bytes[0] << 8) | bytes[1]);
 return (int16_t)((int32_t)(bits ^ 0x8000) - 0x8000);
}
static inline mediastatus webm_block_ts(const WebmDemuxer *demuxer, uint64_t cluster_time, int16_t relative, int64_t *sample, int64_t *pts_ns) {
 const int64_t codec_delay = (int64_t)demuxer->codec_delay_ns;
 if(demuxer->scale_ns == webm_tick_ns) {
  if(cluster_time > (uint64_t)(((int64_t)(UINT64_C(414'720'000'000) / (pcm_rate / 1000U))) - INT16_MIN)) return invalid_media;
  const int64_t tick = (int64_t)cluster_time + relative;
  if(tick < -1000 || tick > ((int64_t)(UINT64_C(414'720'000'000) / (pcm_rate / 1000U)))) return invalid_media;
  *sample = tick * (int64_t)(pcm_rate / 1000U);
  *pts_ns = tick * (int64_t)webm_tick_ns - codec_delay;
  return media_ok;
 }
 const long double raw_ns = ((long double)cluster_time + relative) * (long double)demuxer->scale_ns;
 const long double raw_samples = raw_ns * 48000.0L / 1000000000.0L;
 if(raw_samples < -48000.0L || raw_samples > (long double)UINT64_C(414'720'000'000)) return invalid_media;
 *pts_ns = (int64_t)llroundl(raw_ns) - codec_delay;
 *sample = (int64_t)llroundl(raw_samples);
 return media_ok;
}
static inline int webm_cluster_edge(uint32_t id) {
 switch(id) {
 case UINT32_C(0x114d9b74):
 case UINT32_C(0x1549a966):
 case UINT32_C(0x1654ae6b):
 case webm_cluster_id:
 case webm_cues_id:
 case UINT32_C(0x1941a469):
 case UINT32_C(0x1043a770):
 case UINT32_C(0x1254c367): return 1;
 default: return 0;
 }
}
