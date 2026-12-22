// SPDX-License-Identifier: Apache-2.0
#include "state.h"
#include "grow.h"
#include <stdlib.h>
mediastatus cue_append(observed_cue **entries, size_t *count, size_t *capacity, size_t initial, observed_cue cue) {
 if(*count == *capacity) {
  observed_cue *grown = grow_array(*entries, capacity, *count + 1, initial, SIZE_MAX, sizeof(*grown));
  if(!grown) return media_oom;
  *entries = grown;
 }
 (*entries)[(*count)++] = cue;
 return media_ok;
}
size_t cue_bound(const observed_cue *entries, size_t count, uint64_t time_ns, bool upper) {
 size_t first = 0;
 while(count) {
  const size_t step = count / 2;
  const size_t middle = first + step;
  const uint64_t time = entries[middle].time_ns;
  if(time < time_ns || (upper && time == time_ns)) {
   first = middle + 1;
   count -= step + 1;
  } else {
   count = step;
  }
 }
 return first;
}
mediastatus cue_insert(cue_index *index, uint64_t time_ns, uint64_t position) {
 const observed_cue cue = {time_ns, position};
 if(!index->has_last || position > index->last.position) {
  if(index->has_last && time_ns < index->last.time_ns) return invalid_media;
  const bool duplicate = index->has_last && time_ns == index->last.time_ns;
  index->last = cue;
  index->has_last = true;
  if(duplicate) return media_ok;
  return cue_append(&index->entries, &index->size, &index->capacity, 8, cue);
 }
 if(position == index->last.position) return time_ns == index->last.time_ns ? media_ok : invalid_media;
 if(time_ns > index->last.time_ns) return invalid_media;
 const size_t offset = cue_bound(index->entries, index->size, time_ns, false);
 if(offset < index->size && index->entries[offset].time_ns == time_ns && position < index->entries[offset].position) {
  if(offset && position <= index->entries[offset - 1].position) return invalid_media;
  if(offset + 1 < index->size && position >= index->entries[offset + 1].position) return invalid_media;
  index->entries[offset].position = position;
 }
 return media_ok;
}
bool cue_anchor(const observed_cue *entries, size_t count, uint64_t time_ns, observed_cue *cue) {
 const size_t first = cue_bound(entries, count, time_ns, true);
 if(!first) return false;
 *cue = entries[first - 1];
 return true;
}
static mediastatus webm_append_cue(webmdemux *demuxer, uint64_t time_ns, uint64_t position) {
 return cue_append(&demuxer->cues, &demuxer->cue_count, &demuxer->cue_capacity, 16, (observed_cue){time_ns, position});
}
static int webm_cue_compare(const void *left, const void *right) {
 const observed_cue *a = left;
 const observed_cue *b = right;
 if(a->time_ns != b->time_ns) return a->time_ns < b->time_ns ? -1 : 1;
 return (a->position > b->position) - (a->position < b->position);
}
static mediastatus read_pair(webmdemux *demuxer, uint64_t end, uint32_t first_id, uint32_t second_id, bool seek_id, bool *found, uint64_t *first, uint64_t *second) {
 bool has_first = false, has_second = false;
 while(demuxer->position < end) {
  ebml_element field = {};
  mediastatus status = webm_child(demuxer, end, &field);
  if(status != media_ok) return status;
  if(field.id == first_id) {
   if(seek_id && field.end - field.data != 4) return invalid_media;
   has_first = true;
   status = webm_int(demuxer, &field, first);
  } else if(field.id == second_id) {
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
mediastatus webm_parse_seekhead(webmdemux *demuxer, const ebml_element *parent) {
 while(demuxer->position < parent->end) {
  ebml_element entry = {};
  mediastatus status = webm_child(demuxer, parent->end, &entry);
  if(status != media_ok) return status;
  if(entry.id == UINT32_C(0x4dbb)) {
   uint64_t identifier = 0, position = 0;
   bool found;
   status = read_pair(demuxer, entry.end, UINT32_C(0x53ab), UINT32_C(0x53ac), true, &found, &identifier, &position);
   if(status != media_ok) return status;
   if(found && identifier == webm_cues_id && position < demuxer->segment_end - demuxer->segment_start) demuxer->cues_offset = demuxer->segment_start + position;
  }
  status = webm_cursor_seek(demuxer, entry.end);
  if(status != media_ok) return status;
 }
 return media_ok;
}
typedef struct cue_pts {
 int64_t value;
 bool present;
} cue_pts;
static mediastatus read_block_pts(webmdemux *demuxer, const ebml_element *element, uint64_t cluster_time, cue_pts *pts) {
 if(element->end - element->data > webm_max_block) return invalid_media;
 uint64_t number;
 mediastatus status = webm_cursor_vint(demuxer, element->end, &number);
 if(status != media_ok || number != demuxer->track) return status;
 uint8_t header[3];
 status = webm_cursor_read(demuxer, header, sizeof(header), element->end);
 if(status != media_ok) return status;
 int64_t sample;
 status = webm_block_ts(demuxer, cluster_time, block_relative(header), &sample, &pts->value);
 pts->present = status == media_ok;
 return status;
}
static mediastatus block_group_pts(webmdemux *demuxer, const ebml_element *group, uint64_t cluster_time, cue_pts *pts) {
 bool found = false;
 while(demuxer->position < group->end) {
  ebml_element child;
  mediastatus status = webm_child(demuxer, group->end, &child);
  if(status != media_ok) return status;
  if(child.id == UINT32_C(0xa1)) {
   found = true;
   status = read_block_pts(demuxer, &child, cluster_time, pts);
   if(status != media_ok) return status;
  }
  status = webm_cursor_seek(demuxer, child.end);
  if(status != media_ok) return status;
 }
 return found ? media_ok : invalid_media;
}
static mediastatus scan_cluster(webmdemux *demuxer, const ebml_element *cluster, cue_pts *first, cue_pts *previous, bool *complete, bool *boundary) {
 uint64_t cluster_time = 0;
 bool has_time = false;
 *boundary = false;
 for(unsigned i = 0; i < 64 && demuxer->position < cluster->end; ++i) {
  ebml_element child = {};
  mediastatus status = webm_element(demuxer, cluster->end, &child);
  if(status != media_ok) return status;
  if(cluster->unknown && webm_cluster_edge(child.id)) {
   *boundary = true;
   if(previous && (status = webm_cursor_seek(demuxer, child.header)) != media_ok) return status;
   break;
  }
  if(child.unknown) return invalid_media;
  if(child.id == UINT32_C(0xe7)) {
   has_time = true;
   status = webm_int(demuxer, &child, &cluster_time);
   if(status != media_ok) return status;
  } else if(child.id == UINT32_C(0xa3) || child.id == UINT32_C(0xa0)) {
   if(!has_time) return invalid_media;
   cue_pts pts = {};
   status = child.id == UINT32_C(0xa3) ? read_block_pts(demuxer, &child, cluster_time, &pts) : block_group_pts(demuxer, &child, cluster_time, &pts);
   if(status != media_ok) return status;
   if(pts.present) {
    if(previous) {
     if(previous->present && pts.value < previous->value) return invalid_media;
     *previous = pts;
    }
    if(!first->present) *first = pts;
   }
  }
  status = webm_cursor_seek(demuxer, child.end);
  if(status != media_ok) return status;
  if(!previous && first->present) break;
 }
 *complete = *boundary || demuxer->position >= (cluster->unknown ? demuxer->segment_end : cluster->end);
 return !has_time && (!previous || *complete) ? invalid_media : media_ok;
}
static mediastatus first_pts(webmdemux *demuxer, uint64_t position, cue_pts *first) {
 const uint64_t saved_position = demuxer->position;
 ebml_element cluster = {};
 mediastatus status = webm_cursor_seek(demuxer, position);
 if(status != media_ok) return status;
 status = webm_element(demuxer, demuxer->segment_end, &cluster);
 if(status == media_ok && cluster.id != webm_cluster_id) status = invalid_media;
 if(status == media_ok) {
  bool complete, boundary;
  status = scan_cluster(demuxer, &cluster, first, nullptr, &complete, &boundary);
 }
 const mediastatus restore = webm_cursor_seek(demuxer, saved_position);
 return status == media_ok ? restore : status;
}
mediastatus webm_valid_cue(webmdemux *demuxer, uint64_t cue_target_ns, uint64_t target_ns, uint64_t seen_pos, observed_cue *selected, bool *found) {
 *found = false;
 size_t first = cue_bound(demuxer->cues, demuxer->cue_count, cue_target_ns, true);
 if(!first || demuxer->cues[first - 1].position <= seen_pos) return media_ok;
 for(unsigned attempt = 0; first && attempt < 16; ++attempt) {
  const uint64_t position = demuxer->cues[--first].position;
  cue_pts pts = {};
  const mediastatus status = first_pts(demuxer, position, &pts);
  if(status != media_ok) return status;
  if(pts.present && (pts.value <= 0 || (uint64_t)pts.value <= target_ns)) {
   *selected = (observed_cue){.time_ns = pts.value > 0 ? (uint64_t)pts.value : 0, .position = position};
   *found = true;
   break;
  }
 }
 return media_ok;
}
mediastatus webm_load_cues(webmdemux *demuxer) {
 mediastatus status = media_ok;
 demuxer->cue_count = 0;
 if(demuxer->cues_offset) {
  ebml_element table = {};
  status = webm_cursor_seek(demuxer, demuxer->cues_offset);
  if(status != media_ok) return status;
  status = webm_element(demuxer, demuxer->segment_end, &table);
  if(status != media_ok) return status;
  if(table.id != webm_cues_id || table.unknown) return invalid_media;
  while(demuxer->position < table.end) {
   ebml_element point = {};
   status = webm_child(demuxer, table.end, &point);
   if(status != media_ok) return status;
   if(point.id == UINT32_C(0xbb)) {
    uint64_t time = 0;
    uint64_t position = 0;
    bool has_time = false, has_position = false;
    while(demuxer->position < point.end) {
     ebml_element child = {};
     status = webm_child(demuxer, point.end, &child);
     if(status != media_ok) return status;
     if(child.id == UINT32_C(0xb3)) {
      has_time = true;
      status = webm_int(demuxer, &child, &time);
     } else if(child.id == UINT32_C(0xb7)) {
      uint64_t number = 0, offset = 0;
      bool found;
      status = read_pair(demuxer, child.end, UINT32_C(0xf7), UINT32_C(0xf1), false, &found, &number, &offset);
      if(status != media_ok) return status;
      if(found && number == demuxer->track) {
       position = offset;
       has_position = true;
      }
     }
     if(status != media_ok) return status;
     status = webm_cursor_seek(demuxer, child.end);
     if(status != media_ok) return status;
    }
    if(has_time && has_position && position < demuxer->segment_end - demuxer->segment_start) {
     if(time > UINT64_MAX / demuxer->scale_ns) return invalid_media;
     status = webm_append_cue(demuxer, time * demuxer->scale_ns, demuxer->segment_start + position);
     if(status != media_ok) return status;
    }
   }
   status = webm_cursor_seek(demuxer, point.end);
   if(status != media_ok) return status;
  }
 }
 const bool scan = !demuxer->cue_count;
 if(scan) {
  status = webm_cursor_seek(demuxer, demuxer->first_cluster);
  if(status != media_ok) return status;
  cue_pts previous = {};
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
   cue_pts first = {};
   bool complete, boundary;
   status = scan_cluster(demuxer, &entry, &first, &previous, &complete, &boundary);
   if(status != media_ok) return status;
   if(!complete) break;
   if(first.present) {
    const uint64_t first_pts_ns = first.value > 0 ? (uint64_t)first.value : 0;
    if(!demuxer->cue_count || first_pts_ns > demuxer->cues[demuxer->cue_count - 1u].time_ns) {
     status = webm_append_cue(demuxer, first_pts_ns, entry.header);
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
 } else if(demuxer->cue_count > 1) {
  qsort(demuxer->cues, demuxer->cue_count, sizeof(*demuxer->cues), webm_cue_compare);
  size_t output = 1;
  for(size_t index = 1; index < demuxer->cue_count; ++index) {
   if(demuxer->cues[index].time_ns != demuxer->cues[output - 1u].time_ns) demuxer->cues[output++] = demuxer->cues[index];
  }
  demuxer->cue_count = output;
 }
 demuxer->cues_use_pts = scan;
 demuxer->cues_loaded = true;
 return media_ok;
}
