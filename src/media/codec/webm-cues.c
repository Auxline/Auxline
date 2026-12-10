// SPDX-License-Identifier: Apache-2.0
#include "byte-order.h"
#include "webm-state.h"
#include "grow.h"
#include <stdlib.h>
#include <string.h>
static mediastatus webm_append_cue(WebmDemuxer *demuxer, uint64_t time_ns, uint64_t position, int strict_limit) {
 if(demuxer->cue_count >= webm_max_cues) return strict_limit ? invalid_media : media_ok;
 if(demuxer->cue_count == demuxer->cue_capacity) {
  observed_cue *cues = grow_array(demuxer->cues, &demuxer->cue_capacity, demuxer->cue_count + 1U, 16, webm_max_cues, sizeof(*cues));
  if(!cues) return media_oom;
  demuxer->cues = cues;
 }
 demuxer->cues[demuxer->cue_count++] = (observed_cue){time_ns, position};
 return media_ok;
}
static int webm_cue_compare(const void *left, const void *right) {
 const observed_cue *a = left;
 const observed_cue *b = right;
 if(a->time_ns < b->time_ns) return -1;
 if(a->time_ns > b->time_ns) return 1;
 if(a->position < b->position) return -1;
 if(a->position > b->position) return 1;
 return 0;
}
observed_cue *webm_cue_anchor(WebmDemuxer *demuxer, uint64_t target) {
 size_t first = 0;
 size_t count = demuxer->cue_count;
 while(count) {
  const size_t step = count / 2;
  const size_t middle = first + step;
  if(demuxer->cues[middle].time_ns <= target) {
   first = middle + 1;
   count -= step + 1;
  } else {
   count = step;
  }
 }
 return first == 0 ? nullptr : &demuxer->cues[first - 1];
}
static mediastatus cue_child(WebmDemuxer *demuxer, uint64_t end, size_t *budget, ebml_element *child) {
 if(!*budget) return invalid_media;
 --*budget;
 const mediastatus status = webm_element(demuxer, end, child);
 return status == media_ok && child->unknown ? invalid_media : status;
}
static mediastatus read_pair(WebmDemuxer *demuxer, uint64_t end, uint32_t first_id, uint32_t second_id, bool seek_id, bool *found, uint64_t *first, uint64_t *second) {
 size_t budget = track_nodes_max;
 bool has_first = false, has_second = false;
 while(demuxer->position < end) {
  ebml_element field = {};
  mediastatus status = cue_child(demuxer, end, &budget, &field);
  if(status != media_ok) return status;
  if(field.id == first_id) {
   if(has_first || (seek_id && field.end - field.data != 4)) return invalid_media;
   has_first = true;
   status = webm_int(demuxer, &field, first);
  } else if(field.id == second_id) {
   if(has_second) return invalid_media;
   has_second = true;
   status = webm_int(demuxer, &field, second);
  }
  if(status != media_ok) return status;
  status = webm_cursor_seek(demuxer, field.end);
  if(status != media_ok) return status;
 }
 *found = has_first && has_second;
 return media_ok;
}
mediastatus webm_parse_seekhead(WebmDemuxer *demuxer, const ebml_element *parent) {
 size_t budget = track_nodes_max;
 if(parent->unknown) return invalid_media;
 while(demuxer->position < parent->end) {
  ebml_element entry = {};
  mediastatus status = cue_child(demuxer, parent->end, &budget, &entry);
  if(status != media_ok) return status;
  if(entry.id == UINT32_C(0x4dbb)) {
   uint64_t identifier = 0, position = 0;
   bool found;
   status = read_pair(demuxer, entry.end, UINT32_C(0x53ab), UINT32_C(0x53ac), true, &found, &identifier, &position);
   if(status != media_ok) return status;
   if(found && identifier == webm_cues_id && position < demuxer->segment_end - demuxer->segment_start) {
    demuxer->cues_offset = demuxer->segment_start + position;
    demuxer->has_cues_offset = 1;
   }
  }
  status = webm_cursor_seek(demuxer, entry.end);
  if(status != media_ok) return status;
 }
 return media_ok;
}
static mediastatus read_block_pts(WebmDemuxer *demuxer, const ebml_element *element, uint64_t cluster_time, int *has_pts, int64_t *pts_ns) {
 ebml_vint number = {};
 uint8_t header[3] = {};
 *has_pts = 0;
 *pts_ns = 0;
 if(element->unknown || element->end - element->data > webm_max_block) return invalid_media;
 mediastatus status = webm_cursor_seek(demuxer, element->data);
 if(status != media_ok) return status;
 status = webm_cursor_vint(demuxer, element->end, &number);
 if(status != media_ok) return status;
 if(number.value != demuxer->track) return media_ok;
 if(element->end - demuxer->position < sizeof(header)) return invalid_media;
 status = webm_cursor_read(demuxer, header, sizeof(header), element->end);
 if(status != media_ok) return status;
 const uint16_t raw = (uint16_t)read_be(header, 2);
 int16_t relative = 0;
 memcpy(&relative, &raw, sizeof(relative));
 int64_t sample = 0;
 status = webm_block_ts(demuxer, cluster_time, relative, &sample, pts_ns);
 if(status == media_ok) *has_pts = 1;
 return status;
}
static mediastatus block_group_pts(WebmDemuxer *demuxer, const ebml_element *group, uint64_t cluster_time, int *complete, int *has_pts, int64_t *pts_ns) {
 int found_block = 0;
 size_t budget = 64;
 mediastatus status = media_ok;
 *complete = 0;
 *has_pts = 0;
 *pts_ns = 0;
 if(group->unknown) return invalid_media;
 while(demuxer->position < group->end) {
  ebml_element child = {};
  if(!budget) return media_ok;
  --budget;
  status = webm_element(demuxer, group->end, &child);
  if(status != media_ok) return status;
  if(child.unknown) return invalid_media;
  if(child.id == UINT32_C(0xa1)) {
   if(found_block) return invalid_media;
   found_block = 1;
   status = read_block_pts(demuxer, &child, cluster_time, has_pts, pts_ns);
   if(status != media_ok) return status;
  }
  status = webm_cursor_seek(demuxer, child.end);
  if(status != media_ok) return status;
 }
 if(!found_block) return invalid_media;
 *complete = 1;
 return media_ok;
}
static mediastatus cluster_child(WebmDemuxer *demuxer, const ebml_element *child, int *has_time, uint64_t *time, int *complete, int *has_pts, int64_t *pts_ns) {
 *complete = 1;
 if(child->unknown) return invalid_media;
 if(child->id == UINT32_C(0xe7)) {
  if(*has_time) return invalid_media;
  *has_time = 1;
  return webm_int(demuxer, child, time);
 }
 if(child->id == UINT32_C(0xa3) || child->id == UINT32_C(0xa0)) {
  if(!*has_time) return invalid_media;
  if(child->id == UINT32_C(0xa3)) return read_block_pts(demuxer, child, *time, has_pts, pts_ns);
  return block_group_pts(demuxer, child, *time, complete, has_pts, pts_ns);
 }
 return media_ok;
}
static mediastatus first_pts(WebmDemuxer *demuxer, uint64_t position, int *has_pts, int64_t *pts_ns) {
 const uint64_t saved_position = demuxer->position;
 ebml_element cluster = {};
 mediastatus status = webm_cursor_seek(demuxer, position);
 *has_pts = 0;
 *pts_ns = 0;
 if(status != media_ok) return status;
 status = webm_element(demuxer, demuxer->segment_end, &cluster);
 if(status == media_ok && cluster.id != webm_cluster_id) status = invalid_media;
 if(status == media_ok) {
  uint64_t cluster_time = 0;
  int has_cluster_ts = 0;
  size_t budget = 64;
  while(demuxer->position < cluster.end && budget > 0) {
   ebml_element child = {};
   --budget;
   status = webm_element(demuxer, cluster.end, &child);
   if(status != media_ok) break;
   if(cluster.unknown && webm_cluster_edge(child.id)) break;
   int complete;
   status = cluster_child(demuxer, &child, &has_cluster_ts, &cluster_time, &complete, has_pts, pts_ns);
   if(status != media_ok || !complete) break;
   status = webm_cursor_seek(demuxer, child.end);
   if(status != media_ok || *has_pts) break;
  }
  if(status == media_ok && !has_cluster_ts) status = invalid_media;
 }
 const mediastatus restore = webm_cursor_seek(demuxer, saved_position);
 if(status == media_ok && restore != media_ok) status = restore;
 return status;
}
mediastatus webm_valid_cue(WebmDemuxer *demuxer, uint64_t cue_target_ns, uint64_t target_ns, uint64_t seen_pos, observed_cue *selected, int *found) {
 size_t budget = 16;
 *found = 0;
 *selected = (typeof(*selected)){};
 const observed_cue *anchor = webm_cue_anchor(demuxer, cue_target_ns);
 if(!anchor || anchor->position <= seen_pos) return media_ok;
 size_t first = (size_t)(anchor - demuxer->cues) + 1;
 while(first && budget) {
  int has_pts = 0;
  int64_t pts_ns = 0;
  --first;
  --budget;
  mediastatus status = first_pts(demuxer, demuxer->cues[first].position, &has_pts, &pts_ns);
  if(status != media_ok) return status;
  if(has_pts && (pts_ns <= 0 || (uint64_t)pts_ns <= target_ns)) {
   *selected = (observed_cue){.time_ns = pts_ns > 0 ? (uint64_t)pts_ns : 0, .position = demuxer->cues[first].position};
   *found = 1;
   return media_ok;
  }
 }
 return media_ok;
}
mediastatus webm_load_cues(WebmDemuxer *demuxer) {
 int has_track_cues = 0;
 mediastatus status = media_ok;
 demuxer->cue_count = 0;
 if(demuxer->has_cues_offset) {
  ebml_element table = {};
  status = webm_cursor_seek(demuxer, demuxer->cues_offset);
  if(status != media_ok) return status;
  status = webm_element(demuxer, demuxer->segment_end, &table);
  if(status != media_ok) return status;
  if(table.id != webm_cues_id || table.unknown) return invalid_media;
  size_t point_budget = webm_max_cues;
  while(demuxer->position < table.end) {
   ebml_element point = {};
   status = cue_child(demuxer, table.end, &point_budget, &point);
   if(status != media_ok) return status;
   if(point.id == UINT32_C(0xbb)) {
    uint64_t time = 0;
    uint64_t position = 0;
    int has_time = 0;
    int has_position = 0;
    size_t child_budget = track_nodes_max;
    while(demuxer->position < point.end) {
     ebml_element child = {};
     status = cue_child(demuxer, point.end, &child_budget, &child);
     if(status != media_ok) return status;
     if(child.id == UINT32_C(0xb3)) {
      if(has_time) return invalid_media;
      has_time = 1;
      status = webm_int(demuxer, &child, &time);
     } else if(child.id == UINT32_C(0xb7)) {
      uint64_t number = 0, offset = 0;
      bool found;
      status = read_pair(demuxer, child.end, UINT32_C(0xf7), UINT32_C(0xf1), false, &found, &number, &offset);
      if(status != media_ok) return status;
      if(found && number == demuxer->track) {
       position = offset;
       has_position = 1;
      }
     }
     if(status != media_ok) return status;
     status = webm_cursor_seek(demuxer, child.end);
     if(status != media_ok) return status;
    }
    if(has_time && has_position && position < demuxer->segment_end - demuxer->segment_start) {
     if(time > UINT64_MAX / demuxer->scale_ns) return invalid_media;
     status = webm_append_cue(demuxer, time * demuxer->scale_ns, demuxer->segment_start + position, 1);
     if(status != media_ok) return status;
    }
   }
   status = webm_cursor_seek(demuxer, point.end);
   if(status != media_ok) return status;
  }
 }
 has_track_cues = demuxer->cue_count != 0;
 if(!demuxer->cue_count) {
  status = webm_cursor_seek(demuxer, demuxer->first_cluster);
  if(status != media_ok) return status;
  int has_prev_pts = 0;
  int64_t prev_pts_ns = 0;
  for(size_t cluster_index = 0; cluster_index < 4096 && demuxer->position < demuxer->segment_end; ++cluster_index) {
   ebml_element entry = {};
   status = webm_element(demuxer, demuxer->segment_end, &entry);
   if(status != media_ok) return status;
   if(entry.id != webm_cluster_id) {
    if(entry.unknown) break;
    status = webm_cursor_seek(demuxer, entry.end);
    if(status != media_ok) return status;
    continue;
   }
   uint64_t cluster_time = 0;
   int has_cluster_ts = 0;
   int has_first_pts = 0;
   uint64_t first_pts_ns = 0;
   int complete = 0;
   int boundary = 0;
   unsigned children = 0;
   while(children < 64 && demuxer->position < entry.end) {
    ebml_element child = {};
    int has_pts = 0;
    int64_t pts_ns = 0;
    status = webm_element(demuxer, entry.end, &child);
    if(status != media_ok) return status;
    if(entry.unknown && webm_cluster_edge(child.id)) {
     complete = 1;
     boundary = 1;
     status = webm_cursor_seek(demuxer, child.header);
     if(status != media_ok) return status;
     break;
    }
    int child_complete;
    status = cluster_child(demuxer, &child, &has_cluster_ts, &cluster_time, &child_complete, &has_pts, &pts_ns);
    if(status != media_ok) return status;
    if(!child_complete) break;
    if(has_pts) {
     if(has_prev_pts && pts_ns < prev_pts_ns) return invalid_media;
     prev_pts_ns = pts_ns;
     has_prev_pts = 1;
     if(!has_first_pts) {
      first_pts_ns = pts_ns > 0 ? (uint64_t)pts_ns : 0;
      has_first_pts = 1;
     }
    }
    status = webm_cursor_seek(demuxer, child.end);
    if(status != media_ok) return status;
    ++children;
   }
   if(!entry.unknown && demuxer->position >= entry.end) complete = 1;
   if(entry.unknown && demuxer->position >= demuxer->segment_end) complete = 1;
   if(!complete) break;
   if(!has_cluster_ts) return invalid_media;
   if(has_first_pts) {
    if(demuxer->cue_count >= webm_max_cues) break;
    if(!demuxer->cue_count || first_pts_ns > demuxer->cues[demuxer->cue_count - 1u].time_ns) {
     status = webm_append_cue(demuxer, first_pts_ns, entry.header, 0);
     if(status != media_ok) return status;
    } else if(first_pts_ns < demuxer->cues[demuxer->cue_count - 1u].time_ns) {
     return invalid_media;
    }
   }
   if(!boundary) {
    status = webm_cursor_seek(demuxer, entry.end);
    if(status != media_ok) return status;
   }
  }
 }
 if(demuxer->cue_count > 1) {
  qsort(demuxer->cues, demuxer->cue_count, sizeof(*demuxer->cues), webm_cue_compare);
  size_t output = 1;
  for(size_t index = 1; index < demuxer->cue_count; ++index) {
   if(demuxer->cues[index].time_ns != demuxer->cues[output - 1u].time_ns) demuxer->cues[output++] = demuxer->cues[index];
  }
  demuxer->cue_count = output;
 }
 demuxer->cues_use_pts = !has_track_cues;
 demuxer->cues_loaded = 1;
 return media_ok;
}
