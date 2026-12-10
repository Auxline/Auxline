// SPDX-License-Identifier: Apache-2.0
#include "mp4-samples.h"
#include <string.h>
typedef struct {
 uint64_t first_chunk;
 uint64_t samples_per_chunk;
} mp4_chunk_run;
static int table_count(mp4_bytes table, size_t stride, uint64_t limit, uint64_t *count) {
 uint64_t version = 0;
 uint64_t entries = 0;
 if(!stride || !mp4_uint(table, 0, 1, &version) || version || !mp4_uint(table, 4, 4, &entries) || entries > limit || entries > (SIZE_MAX - 8) / stride ||
    table.size != 8 + (size_t)entries * stride)
  return 0;
 *count = entries;
 return 1;
}
int mp4_tables_parse(const uint8_t *bytes, size_t size, mp4_tables *tables) {
 *tables = (typeof(*tables)){};
 size_t offset = 0;
 size_t budget = 100'000;
 while(offset < size) {
  if(budget-- == 0) return mp4_tables_invalid;
  mp4_box_header box;
  mp4_bytes payload;
  if(!mp4_next_box((mp4_bytes){bytes, size}, &offset, &box, &payload)) return mp4_tables_invalid;
  mp4_bytes *table = nullptr;
  switch(box.type) {
  case UINT32_C(0x73747364): table = &tables->sample_description; break;
  case UINT32_C(0x7374737a): table = &tables->sample_sizes; break;
  case UINT32_C(0x73747363): table = &tables->sample_to_chunk; break;
  case UINT32_C(0x7374636f): table = &tables->chunk_offsets; break;
  case UINT32_C(0x636f3634): table = &tables->wide_offsets; break;
  case UINT32_C(0x73747473): table = &tables->sample_timing; break;
  case UINT32_C(0x63747473): table = &tables->comp_offsets; break;
  }
  if(table) {
   if(table->data) return mp4_tables_invalid;
   *table = payload;
  }
 }
 return 0;
}
static int read_run(mp4_bytes table, uint64_t index, mp4_chunk_run *run) {
 if(index > (SIZE_MAX - 8) / 12) return 0;
 const size_t offset = 8 + (size_t)index * 12;
 uint64_t description = 0;
 if(!mp4_uint(table, offset, 4, &run->first_chunk) || !mp4_uint(table, offset + 4, 4, &run->samples_per_chunk) || !mp4_uint(table, offset + 8, 4, &description) || description != 1)
  return 0;
 return 1;
}
mediastatus mp4_build_samples(const mp4_tables *tables, const mp4_data_range *media, size_t regions, mp4_sample *samples, size_t sample_count, uint64_t *length) {
 uint64_t version = 0, fixed = 0;
 if(!mp4_uint(tables->sample_sizes, 0, 1, &version) || version || !mp4_uint(tables->sample_sizes, 4, 4, &fixed) || fixed > 65536) return invalid_media;
 if(tables->sample_sizes.size != (fixed ? 12 : 12 + sample_count * 4)) return invalid_media;
 uint64_t run_count = 0;
 if(!table_count(tables->sample_to_chunk, 12, mp4_sample_cap, &run_count) || !run_count) return invalid_media;
 mp4_chunk_run previous = {};
 uint64_t mapped = 0;
 for(uint64_t i = 0; i < run_count; ++i) {
  mp4_chunk_run run = {};
  if(!read_run(tables->sample_to_chunk, i, &run) || !run.samples_per_chunk || run.samples_per_chunk > sample_count ||
     (i == 0 ? run.first_chunk != 1 : run.first_chunk <= previous.first_chunk))
   return invalid_media;
  if(i) {
   if(mapped > sample_count || run.first_chunk - previous.first_chunk > (sample_count - mapped) / previous.samples_per_chunk) return invalid_media;
   mapped += (run.first_chunk - previous.first_chunk) * previous.samples_per_chunk;
  }
  previous = run;
 }
 const int has_offsets = tables->chunk_offsets.size != 0;
 const int has_wide = tables->wide_offsets.size != 0;
 if(has_offsets == has_wide) return invalid_media;
 const mp4_bytes offsets = has_wide ? tables->wide_offsets : tables->chunk_offsets;
 const unsigned offset_width = has_wide ? 8 : 4;
 uint64_t chunk_count = 0;
 if(!table_count(offsets, offset_width, mp4_sample_cap, &chunk_count) || !chunk_count || previous.first_chunk > chunk_count) return invalid_media;
 const uint64_t last_chunk_count = chunk_count + 1 - previous.first_chunk;
 if(mapped > sample_count || last_chunk_count > (sample_count - mapped) / previous.samples_per_chunk) return invalid_media;
 mapped += last_chunk_count * previous.samples_per_chunk;
 if(mapped != sample_count) return invalid_media;
 uint64_t timing_entries = 0;
 if(!table_count(tables->sample_timing, 8, mp4_sample_cap, &timing_entries)) return invalid_media;
 uint64_t frames = 0;
 uint64_t duration = 0;
 for(uint64_t i = 0; i < timing_entries; ++i) {
  uint64_t count = 0;
  uint64_t delta = 0;
  const size_t offset = 8 + (size_t)i * 8;
  if(!mp4_uint(tables->sample_timing, offset, 4, &count) || !mp4_uint(tables->sample_timing, offset + 4, 4, &delta)) return invalid_media;
  if(!count || frames > sample_count || count > sample_count - frames || !delta || delta > 1024 || (delta != 1024 && (count != 1 || frames + count != sample_count)))
   return no_source;
  if(count > (UINT64_MAX - duration) / delta) return invalid_media;
  frames += count;
  duration += count * delta;
 }
 if(frames != sample_count || !duration) return invalid_media;
 if(tables->comp_offsets.size) {
  uint64_t comp_version = 0;
  uint64_t flags = 0;
  uint64_t entries = 0;
  if(!mp4_uint(tables->comp_offsets, 0, 1, &comp_version) || comp_version > 1 || !mp4_uint(tables->comp_offsets, 1, 3, &flags) || flags ||
     !mp4_uint(tables->comp_offsets, 4, 4, &entries) || entries > mp4_sample_cap || entries > (SIZE_MAX - 8) / 8 || tables->comp_offsets.size != 8 + (size_t)entries * 8)
   return invalid_media;
  uint64_t comp_samples = 0;
  int shifted = 0;
  for(uint64_t i = 0; i < entries; ++i) {
   uint64_t count = 0;
   uint64_t offset = 0;
   const size_t position = 8 + (size_t)i * 8;
   if(!mp4_uint(tables->comp_offsets, position, 4, &count) || !mp4_uint(tables->comp_offsets, position + 4, 4, &offset) || !count || comp_samples > sample_count ||
      count > sample_count - comp_samples)
    return invalid_media;
   comp_samples += count;
   shifted |= offset != 0;
  }
  if(comp_samples != sample_count) return invalid_media;
  if(shifted) return no_source;
 }
 for(size_t i = 0; i < regions; ++i) {
  if(media[i].data > media[i].end) return invalid_media;
 }
 mp4_chunk_run current = {};
 mp4_chunk_run next = {};
 if(!read_run(tables->sample_to_chunk, 0, &current)) return invalid_media;
 uint64_t run_index = 0;
 next = run_count > 1 ? (mp4_chunk_run){} : (mp4_chunk_run){chunk_count + 1, 0};
 if(run_count > 1 && !read_run(tables->sample_to_chunk, 1, &next)) return invalid_media;
 uint64_t sample_index = 0;
 uint64_t prior_end = 0;
 size_t region = 0;
 for(uint64_t chunk = 1; chunk <= chunk_count; ++chunk) {
  if(chunk == next.first_chunk) {
   current = next;
   ++run_index;
   if(run_index + 1 < run_count) {
    if(!read_run(tables->sample_to_chunk, run_index + 1, &next)) return invalid_media;
   } else {
    next.first_chunk = chunk_count + 1;
    next.samples_per_chunk = 0;
   }
  }
  uint64_t offset = 0;
  const size_t offset_pos = 8 + (size_t)(chunk - 1) * offset_width;
  if(!mp4_uint(offsets, offset_pos, offset_width, &offset)) return invalid_media;
  if(offset < prior_end) return no_source;
  while(region < regions && offset >= media[region].end) ++region;
  if(region >= regions || offset < media[region].data) return invalid_media;
  const mp4_data_range range = media[region];
  for(uint64_t i = 0; i < current.samples_per_chunk; ++i) {
   if(sample_index >= sample_count) return invalid_media;
   uint64_t size = fixed;
   if(!fixed && !mp4_uint(tables->sample_sizes, 12 + (size_t)sample_index * 4, 4, &size)) return invalid_media;
   if(!size || size > 65536 || offset > range.end || size > range.end - offset) return invalid_media;
   samples[sample_index].offset = offset;
   samples[sample_index].size = (uint32_t)size;
   offset += size;
   ++sample_index;
  }
  prior_end = offset;
 }
 if(sample_index != sample_count) return invalid_media;
 *length = duration;
 return media_ok;
}
