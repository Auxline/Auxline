// SPDX-License-Identifier: Apache-2.0
#include "webm-packets.h"
#include "abi.h"
#include "webm-lacing.h"
#include <stdlib.h>
#include <string.h>
static webm_queued *webm_pop_packet(WebmDemuxer *demuxer) {
 webm_queued *head = demuxer->pending_head;
 demuxer->pending_head = head->next;
 if(!demuxer->pending_head) demuxer->pending_tail = nullptr;
 return head;
}
void webm_clear_pending(WebmDemuxer *demuxer) {
 while(demuxer->pending_head) {
  webm_queued *packet = webm_pop_packet(demuxer);
  if(packet->view.trim_end) free(packet);
 }
 free(demuxer->laced_packets);
 free(demuxer->pending_pad_packet);
 free(demuxer->delivered_pad_packet);
 demuxer->laced_packets = nullptr;
 demuxer->pending_pad_packet = nullptr;
 demuxer->delivered_pad_packet = nullptr;
}
static void webm_queue_packets(WebmDemuxer *demuxer, webm_queued *head, webm_queued *tail) {
 if(!demuxer->pending_tail) demuxer->pending_head = head;
 else demuxer->pending_tail->next = head;
 demuxer->pending_tail = tail;
}
static void webm_queue_padding(WebmDemuxer *demuxer) {
 webm_queued *padding = demuxer->pending_pad_packet;
 if(!padding) return;
 webm_queue_packets(demuxer, padding, padding);
 demuxer->pending_pad_packet = nullptr;
}
static mediastatus webm_grow_block(WebmDemuxer *demuxer, size_t needed) {
 if(needed <= demuxer->block_capacity) return media_ok;
 void *allocation = realloc(demuxer->block, needed);
 if(!allocation) return media_oom;
 demuxer->block = allocation;
 demuxer->block_capacity = needed;
 return media_ok;
}
static mediastatus webm_check_pts(WebmDemuxer *demuxer, int64_t pts_ns) {
 if(pts_ns < demuxer->last_pts_ns) return invalid_media;
 demuxer->last_pts_ns = pts_ns;
 if(demuxer->pending_anchor == UINT64_MAX) demuxer->pending_anchor = pts_ns > 0 ? (uint64_t)pts_ns : 0;
 return media_ok;
}
static mediastatus webm_finish_cluster(WebmDemuxer *demuxer) {
 if(!demuxer->has_cluster_ts) return invalid_media;
 if(demuxer->pending_anchor != UINT64_MAX) {
  const mediastatus status = cue_insert(&demuxer->observed, demuxer->pending_anchor, demuxer->cluster_start);
  if(status != media_ok) return status;
 }
 demuxer->pending_anchor = UINT64_MAX;
 demuxer->has_cluster_ts = 0;
 demuxer->cluster_end = 0;
 demuxer->cluster_unknown = 0;
 return media_ok;
}
static mediastatus webm_read_block(WebmDemuxer *demuxer, const ebml_element *element, bool borrow, const uint8_t **bytes) {
 const uint64_t size64 = element->end - element->data;
 *bytes = nullptr;
 if(!size64 || size64 > webm_max_block) return invalid_media;
 const size_t size = (size_t)size64;
 uint8_t prefix[8];
 size_t head = 0;
 if(size > 4096) {
  const mediastatus status = webm_cursor_read(demuxer, prefix, sizeof(prefix), element->end);
  if(status != media_ok) return status;
  ebml_vint number;
  if(!ebml_vint_decode(prefix, sizeof(prefix), &number)) return invalid_media;
  if(number.value != demuxer->track) return media_ok;
  head = sizeof(prefix);
 } else if(borrow) {
  size_t available = 0;
  const iorc status = io_view_borrow(demuxer->io, bytes, &available);
  if(status != io_ok) return packet_status(status);
  if(*bytes && available >= size) return webm_cursor_seek(demuxer, element->end);
  *bytes = nullptr;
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
 if(!ebml_vint_decode(bytes, size, &number)) return invalid_media;
 if(number.value != demuxer->track) return media_ok;
 if(size - number.width < 3 || !demuxer->has_cluster_ts) return invalid_media;
 const int16_t relative = block_relative(bytes + number.width);
 int64_t absolute = 0;
 int64_t pts_ns = 0;
 mediastatus status = webm_block_ts(demuxer, demuxer->cluster_time, relative, &absolute, &pts_ns);
 if(status != media_ok) return status;
 status = webm_check_pts(demuxer, pts_ns);
 if(status != media_ok) return status;
 const uint8_t flags = bytes[number.width + 2u];
 const unsigned mode = (unsigned)((flags >> 1) & 3u);
 const uint8_t *payload = bytes + number.width + 3u;
 const size_t payload_size = size - number.width - 3u;
 if(!payload_size) return invalid_media;
 const size_t *frame_sizes = &payload_size;
 size_t frame_count = 1;
 webm_lacing lacing;
 if(mode) {
  if(!demuxer->lacing || !webm_lacing_decode(payload, payload_size, mode, webm_max_block, &lacing)) return invalid_media;
  payload += lacing.header_size;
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
 webm_queued *last = nullptr;
 webm_queued *padded = nullptr;
 for(size_t index = 0; index < frame_count; ++index) {
  const size_t packet_size = frame_sizes[index];
  if(packet_size > 65536) return invalid_media;
  const int frames = opus_packet_samples(payload, (int)packet_size, demuxer->streams);
  if(frames <= 0) return invalid_media;
  const uint32_t trim_start = remaining_trim < (uint64_t)frames ? (uint32_t)remaining_trim : (uint32_t)frames;
  const uint32_t trim_end = index + 1u == frame_count && padding > 0 ? (uint32_t)trim : 0;
  remaining_trim -= trim_start;
  if(trim_end > (uint32_t)frames) return invalid_media;
  webm_queued *packet;
  const uint8_t *data = payload;
  if(trim_end) {
   packet = malloc(sizeof(*packet) + packet_size);
   if(!packet) return media_oom;
   memcpy(packet + 1, payload, packet_size);
   data = (const uint8_t *)(packet + 1);
   padded = packet;
  } else {
   if(index == 1) {
    demuxer->laced_packets = malloc((frame_count - 1) * sizeof(*demuxer->laced_packets));
    if(!demuxer->laced_packets) return media_oom;
   }
   packet = index == 0 ? &demuxer->inline_packet : &demuxer->laced_packets[index - 1];
   if(last) last->next = packet;
   last = packet;
  }
  *packet = (webm_queued){
  .view = {.data = data, .timestamp_samples = sample, .frames = (uint32_t)frames, .opus_bytes = (uint32_t)packet_size, .trim_start = trim_start, .trim_end = trim_end}};
  sample += frames;
  payload += packet_size;
 }
 if(remaining_trim) return invalid_media;
 webm_queue_padding(demuxer);
 if(last) webm_queue_packets(demuxer, &demuxer->inline_packet, last);
 demuxer->pending_pad_packet = padded;
 if(sample > 0 && (uint64_t)sample > demuxer->seen_through) demuxer->seen_through = (uint64_t)sample;
 return media_ok;
}
static mediastatus webm_parse_group(WebmDemuxer *demuxer, const ebml_element *group) {
 const uint8_t *block = nullptr;
 size_t block_size = 0;
 int64_t padding = 0;
 mediastatus status = media_ok;
 while(demuxer->position < group->end) {
  ebml_element child = {};
  status = webm_child(demuxer, group->end, &child);
  if(status != media_ok) return status;
  if(child.id == UINT32_C(0xa1)) {
   status = webm_read_block(demuxer, &child, false, &block);
   if(status != media_ok) return status;
   block_size = (size_t)(child.end - child.data);
  } else if(child.id == UINT32_C(0x75a2)) {
   status = webm_signed_int(demuxer, &child, &padding);
   if(status != media_ok) return status;
  }
  status = webm_cursor_seek(demuxer, child.end);
  if(status != media_ok) return status;
 }
 if(!block_size) return invalid_media;
 if(block) return webm_parse_block(demuxer, block, block_size, padding);
 return media_ok;
}
mediastatus webm_fill_pending(WebmDemuxer *demuxer) {
 mediastatus status = media_ok;
 while(!demuxer->pending_head && demuxer->position < demuxer->segment_end) {
  if(!demuxer->cluster_end || demuxer->position >= demuxer->cluster_end) {
   if(demuxer->cluster_end) {
    status = webm_finish_cluster(demuxer);
    if(status != media_ok) return status;
   }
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
 if(demuxer->position >= demuxer->segment_end) webm_queue_padding(demuxer);
 return media_ok;
}
mediastatus webm_next(void *state, packet_view *packet) {
 WebmDemuxer *demuxer = state;
 demuxer->start_pos = 0;
 if(demuxer->delivered_pad_packet) {
  free(demuxer->delivered_pad_packet);
  demuxer->delivered_pad_packet = nullptr;
 }
 if(!demuxer->pending_head) {
  free(demuxer->laced_packets);
  demuxer->laced_packets = nullptr;
  const mediastatus status = webm_fill_pending(demuxer);
  if(status != media_ok) return status == media_eof ? invalid_state : status;
 }
 if(!demuxer->pending_head) return media_eof;
 webm_queued *head = webm_pop_packet(demuxer);
 if(head->view.trim_end) demuxer->delivered_pad_packet = head;
 *packet = head->view;
 return media_ok;
}
