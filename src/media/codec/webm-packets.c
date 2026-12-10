// SPDX-License-Identifier: Apache-2.0
#include "byte-order.h"
#include "webm-packets.h"
#include "opus-header.h"
#include "webm-lacing.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
void webm_clear_pending(WebmDemuxer *demuxer) {
 free(demuxer->laced_packets);
 free(demuxer->owned_pad_packet);
 demuxer->laced_packets = nullptr;
 demuxer->owned_pad_packet = nullptr;
 demuxer->pending_head = nullptr;
 demuxer->pending_tail = nullptr;
 demuxer->padding_read = false;
 demuxer->pending_pad_packet = nullptr;
}
static void webm_queue_packet(WebmDemuxer *demuxer, webm_queued *packet) {
 if(!demuxer->pending_tail) demuxer->pending_head = packet;
 else demuxer->pending_tail->next = packet;
 demuxer->pending_tail = packet;
}
static void webm_pop_packet(WebmDemuxer *demuxer, packet_view *packet) {
 const webm_queued *head = demuxer->pending_head;
 demuxer->pending_head = head->next;
 if(!demuxer->pending_head) demuxer->pending_tail = nullptr;
 demuxer->padding_read = head == demuxer->owned_pad_packet;
 *packet = (packet_view){.format = codec_opus,
                         .data = head->data,
                         .size_bytes = head->size,
                         .timestamp_samples = head->timestamp_samples,
                         .trim_start = head->trim_start,
                         .trim_end = head->trim_end,
                         .opus_samples = head->opus_samples};
}
static mediastatus webm_grow_block(WebmDemuxer *demuxer, size_t needed) {
 if(needed > webm_max_block) return invalid_media;
 if(needed <= demuxer->block_capacity) return media_ok;
 void *allocation = realloc(demuxer->block, needed);
 if(!allocation) return media_oom;
 demuxer->block = allocation;
 demuxer->block_capacity = needed;
 return media_ok;
}
static mediastatus webm_check_pts(WebmDemuxer *demuxer, int64_t pts_ns) {
 if(demuxer->has_last_pts && pts_ns < demuxer->last_pts_ns) return invalid_media;
 demuxer->last_pts_ns = pts_ns;
 demuxer->has_last_pts = 1;
 if(!demuxer->has_anchor) {
  demuxer->pending_anchor = pts_ns > 0 ? (uint64_t)pts_ns : 0;
  demuxer->has_anchor = 1;
 }
 return media_ok;
}
static mediastatus webm_finish_cluster(WebmDemuxer *demuxer) {
 if(!demuxer->has_cluster_ts) return invalid_media;
 if(demuxer->has_anchor) {
  const mediastatus status = cue_insert(&demuxer->observed, demuxer->pending_anchor, demuxer->cluster_start);
  if(status != media_ok) return status;
 }
 demuxer->has_anchor = 0;
 demuxer->has_cluster_ts = 0;
 demuxer->cluster_end = 0;
 demuxer->cluster_unknown = 0;
 return media_ok;
}
static mediastatus webm_read_block(WebmDemuxer *demuxer, const ebml_element *element, bool borrow, const uint8_t **bytes) {
 const uint64_t size64 = element->end - element->data;
 *bytes = nullptr;
 if(element->unknown || !size64 || size64 > webm_max_block || size64 > SIZE_MAX || demuxer->position > element->end || size64 > element->end - demuxer->position)
  return invalid_media;
 const size_t size = (size_t)size64;
 uint8_t prefix[8];
 size_t head = 0;
 if(size > 4096) {
  const mediastatus status = webm_cursor_read(demuxer, prefix, sizeof(prefix), element->end);
  if(status != media_ok) return status;
  ebml_vint number;
  size_t consumed;
  if(!ebml_vint_decode(prefix, sizeof(prefix), 0, &number, &consumed)) return invalid_media;
  if(number.value != demuxer->track) return media_ok;
  head = sizeof(prefix);
 } else if(borrow && demuxer->io.borrow) {
  const iorc status = demuxer->io.borrow(demuxer->io.context, size, bytes);
  if(status != io_ok) return packet_status(status);
  if(*bytes) {
   demuxer->position += size;
   return media_ok;
  }
 }
 mediastatus status = webm_grow_block(demuxer, size);
 if(status != media_ok) return status;
 if(head) memcpy(demuxer->block, prefix, sizeof(prefix));
 status = webm_cursor_read(demuxer, demuxer->block + head, size - head, element->end);
 if(status == media_ok) *bytes = demuxer->block;
 return status;
}
static mediastatus webm_parse_block(WebmDemuxer *demuxer, const uint8_t *bytes, size_t size, int64_t padding) {
 ebml_vint number = {};
 size_t consumed = 0;
 if(!ebml_vint_decode(bytes, size, 0, &number, &consumed)) return invalid_media;
 if(number.value != demuxer->track) return media_ok;
 if(size - consumed < 3 || !demuxer->has_cluster_ts) return invalid_media;
 const uint16_t raw_relative = (uint16_t)read_be(bytes + consumed, 2);
 int16_t relative = 0;
 memcpy(&relative, &raw_relative, sizeof(relative));
 int64_t absolute = 0;
 int64_t pts_ns = 0;
 mediastatus status = webm_block_ts(demuxer, demuxer->cluster_time, relative, &absolute, &pts_ns);
 if(status != media_ok) return status;
 status = webm_check_pts(demuxer, pts_ns);
 if(status != media_ok) return status;
 if(demuxer->pending_pad_packet) {
  webm_queue_packet(demuxer, demuxer->pending_pad_packet);
  demuxer->pending_pad_packet = nullptr;
 }
 const uint8_t flags = bytes[consumed + 2u];
 const unsigned mode = (unsigned)((flags >> 1) & 3u);
 const uint8_t *payload = bytes + consumed + 3u;
 const size_t payload_size = size - consumed - 3u;
 if(!payload_size) return invalid_media;
 const size_t *frame_sizes = &payload_size;
 size_t frame_count = 1;
 size_t remaining = payload_size;
 webm_lacing lacing;
 if(mode) {
  if(!demuxer->lacing || !webm_lacing_decode(payload, payload_size, mode, webm_max_block, &lacing)) return invalid_media;
  payload += lacing.header_size;
  remaining -= lacing.header_size;
  frame_sizes = lacing.frame_sizes;
  frame_count = lacing.frame_count;
 }
 if(!demuxer->has_origin) {
  demuxer->origin_sample = absolute;
  demuxer->has_origin = 1;
 }
 int64_t sample = absolute - demuxer->origin_sample - (int64_t)demuxer->delay;
 if(sample < -48000) return invalid_media;
 uint64_t trim = 0;
 if(padding) {
  if(padding == INT64_MIN) return invalid_media;
  const uint64_t padding_ns = (uint64_t)(padding < 0 ? -padding : padding);
  status = webm_ns_to_samples(padding_ns, &trim);
  if(status != media_ok) return status;
 }
 uint64_t remaining_trim = padding < 0 ? trim : 0;
 if(remaining_trim) {
  const uint8_t *check_payload = payload;
  size_t check_remaining = remaining;
  uint64_t available = 0;
  for(size_t index = 0; index < frame_count; ++index) {
   const size_t packet_size = frame_sizes[index];
   if(!packet_size || packet_size > check_remaining || packet_size > 65536) return invalid_media;
   const int frames = packet_samples(check_payload, packet_size, demuxer->streams);
   if(frames <= 0 || frames > 5760 || ckd_add(&available, available, (uint64_t)frames)) return invalid_media;
   check_payload += packet_size;
   check_remaining -= packet_size;
  }
  if(check_remaining || remaining_trim > available) return invalid_media;
 }
 for(size_t index = 0; index < frame_count; ++index) {
  const size_t packet_size = frame_sizes[index];
  if(!packet_size || packet_size > remaining || packet_size > 65536) return invalid_media;
  const int frames = packet_samples(payload, packet_size, demuxer->streams);
  if(frames <= 0 || frames > 5760) return invalid_media;
  const uint32_t trim_start = remaining_trim < (uint64_t)frames ? (uint32_t)remaining_trim : (uint32_t)frames;
  const uint32_t trim_end = index + 1u == frame_count && padding > 0 ? (uint32_t)trim : 0;
  remaining_trim -= trim_start;
  if((uint64_t)trim_start + (uint64_t)trim_end > (uint64_t)frames) return invalid_media;
  webm_queued *packet;
  const uint8_t *data = payload;
  if(trim_end) {
   packet = malloc(sizeof(*packet) + packet_size);
   if(!packet) return media_oom;
   memcpy(packet + 1, payload, packet_size);
   data = (const uint8_t *)(packet + 1);
   demuxer->owned_pad_packet = packet;
   demuxer->pending_pad_packet = packet;
  } else {
   if(index == 1) {
    demuxer->laced_packets = malloc((frame_count - 1) * sizeof(*demuxer->laced_packets));
    if(!demuxer->laced_packets) return media_oom;
   }
   packet = index == 0 ? &demuxer->inline_packet : &demuxer->laced_packets[index - 1];
  }
  *packet = (webm_queued){.data = data, .size = packet_size, .timestamp_samples = sample, .trim_start = trim_start, .trim_end = trim_end, .opus_samples = (uint32_t)frames};
  if(!trim_end) webm_queue_packet(demuxer, packet);
  if(sample > INT64_MAX - frames) return invalid_media;
  sample += frames;
  if(sample > 0 && (uint64_t)sample > demuxer->seen_through) demuxer->seen_through = (uint64_t)sample;
  payload += packet_size;
  remaining -= packet_size;
 }
 if(remaining || remaining_trim) return invalid_media;
 return media_ok;
}
static mediastatus webm_parse_group(WebmDemuxer *demuxer, const ebml_element *group) {
 int found_block = 0;
 const uint8_t *block = nullptr;
 size_t block_size = 0;
 int has_padding = 0;
 int64_t padding = 0;
 size_t budget = track_nodes_max;
 mediastatus status = media_ok;
 if(group->unknown) return invalid_media;
 while(demuxer->position < group->end) {
  if(!budget) return invalid_media;
  --budget;
  ebml_element child = {};
  status = webm_element(demuxer, group->end, &child);
  if(status != media_ok) return status;
  if(child.unknown) return invalid_media;
  if(child.id == UINT32_C(0xa1)) {
   if(found_block || child.end == child.data) return invalid_media;
   found_block = 1;
   status = webm_read_block(demuxer, &child, false, &block);
   if(status != media_ok) return status;
   block_size = (size_t)(child.end - child.data);
  } else if(child.id == UINT32_C(0x75a2)) {
   if(has_padding) return invalid_media;
   has_padding = 1;
   status = webm_signed_int(demuxer, &child, &padding);
   if(status != media_ok) return status;
  }
  status = webm_cursor_seek(demuxer, child.end);
  if(status != media_ok) return status;
 }
 if(!found_block) return invalid_media;
 if(block) return webm_parse_block(demuxer, block, block_size, padding);
 return media_ok;
}
mediastatus webm_fill_pending(WebmDemuxer *demuxer) {
 size_t budget = 200'000;
 mediastatus status = media_ok;
 while(!demuxer->pending_head && demuxer->position < demuxer->segment_end) {
  if(!budget) return invalid_media;
  --budget;
  if(!demuxer->cluster_end || demuxer->position >= demuxer->cluster_end) {
   if(demuxer->cluster_end) {
    status = webm_finish_cluster(demuxer);
    if(status != media_ok) return status;
   }
   demuxer->cluster_end = 0;
   if(demuxer->position >= demuxer->segment_end) break;
   ebml_element top = {};
   status = webm_element(demuxer, demuxer->segment_end, &top);
   if(status != media_ok) return status;
   if(top.id != webm_cluster_id) {
    if(top.unknown) return invalid_media;
    status = webm_cursor_seek(demuxer, top.end);
    if(status != media_ok) return status;
    continue;
   }
   webm_enter_cluster(demuxer, &top);
  }
  if(demuxer->position >= demuxer->cluster_end) continue;
  ebml_element child = {};
  status = webm_element(demuxer, demuxer->cluster_end, &child);
  if(status != media_ok) return status;
  if(demuxer->cluster_unknown && webm_cluster_edge(child.id)) {
   status = webm_finish_cluster(demuxer);
   if(status != media_ok) return status;
   status = webm_cursor_seek(demuxer, child.header);
   if(status != media_ok) return status;
   continue;
  }
  if(child.unknown) return invalid_media;
  if(child.id == UINT32_C(0xe7)) {
   if(demuxer->has_cluster_ts) return invalid_media;
   demuxer->has_cluster_ts = 1;
   status = webm_int(demuxer, &child, &demuxer->cluster_time);
  } else if(child.id == UINT32_C(0xa3)) {
   const uint8_t *bytes;
   status = webm_read_block(demuxer, &child, true, &bytes);
   if(status == media_ok && bytes) status = webm_parse_block(demuxer, bytes, (size_t)(child.end - child.data), 0);
  } else if(child.id == UINT32_C(0xa0)) {
   status = webm_parse_group(demuxer, &child);
  }
  if(status != media_ok) return status;
  status = webm_cursor_seek(demuxer, child.end);
  if(status != media_ok) return status;
 }
 if(demuxer->cluster_end && demuxer->position >= demuxer->cluster_end) {
  status = webm_finish_cluster(demuxer);
  if(status != media_ok) return status;
 }
 if(demuxer->position >= demuxer->segment_end && demuxer->pending_pad_packet) {
  webm_queue_packet(demuxer, demuxer->pending_pad_packet);
  demuxer->pending_pad_packet = nullptr;
 }
 return media_ok;
}
mediastatus webm_next(void *state, packet_view *packet) {
 WebmDemuxer *demuxer = state;
 demuxer->start_pos = 0;
 if(demuxer->padding_read) {
  free(demuxer->owned_pad_packet);
  demuxer->owned_pad_packet = nullptr;
 }
 demuxer->padding_read = false;
 if(!demuxer->pending_head) {
  free(demuxer->laced_packets);
  demuxer->laced_packets = nullptr;
  const mediastatus status = webm_fill_pending(demuxer);
  if(status != media_ok) return status == media_eof ? invalid_state : status;
 }
 if(!demuxer->pending_head) return media_eof;
 webm_pop_packet(demuxer, packet);
 return media_ok;
}
