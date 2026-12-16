// SPDX-License-Identifier: Apache-2.0
#include "cue-index.h"
#include "grow.h"
#include <stdlib.h>
mediastatus cue_append(observed_cue **entries, size_t *count, size_t *capacity, size_t initial, observed_cue cue) {
 if(*count == *capacity) {
  observed_cue *grown = grow_array(*entries, capacity, *count + 1, initial, webm_max_cues, sizeof(*grown));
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
  if(duplicate || index->size >= webm_max_cues) return media_ok;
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
bool cue_anchor(const cue_index *index, uint64_t time_ns, observed_cue *cue) {
 const size_t first = cue_bound(index->entries, index->size, time_ns, true);
 *cue = first ? index->entries[first - 1] : (observed_cue){};
 return first != 0;
}
