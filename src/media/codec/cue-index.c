// SPDX-License-Identifier: Apache-2.0
#include "cue-index.h"
#include "grow.h"
#include <stdlib.h>
static bool reserve_entries(cue_index *index, size_t needed) {
 if(needed <= index->capacity) return true;
 observed_cue *entries = grow_array(index->entries, &index->capacity, needed, 8, webm_max_cues, sizeof(*entries));
 if(!entries) return false;
 index->entries = entries;
 return true;
}
static size_t lower_time(const cue_index *index, uint64_t time_ns) {
 size_t first = 0;
 size_t count = index->size;
 while(count) {
  const size_t step = count / 2;
  const size_t middle = first + step;
  if(index->entries[middle].time_ns < time_ns) {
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
  if(duplicate || index->size >= webm_max_cues) return media_ok;
  if(!reserve_entries(index, index->size + 1)) return media_oom;
  index->entries[index->size++] = cue;
  return media_ok;
 }
 if(position == index->last.position) return time_ns == index->last.time_ns ? media_ok : invalid_media;
 if(time_ns > index->last.time_ns) return invalid_media;
 const size_t offset = lower_time(index, time_ns);
 if(offset < index->size && index->entries[offset].time_ns == time_ns && position < index->entries[offset].position) {
  if(offset && position <= index->entries[offset - 1].position) return invalid_media;
  if(offset + 1 < index->size && position >= index->entries[offset + 1].position) return invalid_media;
  index->entries[offset].position = position;
 }
 return media_ok;
}
bool cue_anchor(const cue_index *index, uint64_t time_ns, observed_cue *cue) {
 cue->time_ns = 0;
 cue->position = 0;
 size_t first = lower_time(index, time_ns);
 if(first < index->size && index->entries[first].time_ns == time_ns) ++first;
 if(!first) return false;
 *cue = index->entries[first - 1];
 return true;
}
