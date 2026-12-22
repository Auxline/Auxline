// SPDX-License-Identifier: Apache-2.0
#include "segments.h"
#include "bytes.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
static mediastatus aac_set_segments(aacdemux *state, size_t count) {
 const uint64_t end = state->segment_ends[count - 1U];
 if(end > UINT64_C(414'720'000'000)) return no_source;
 state->segment_count = count;
 state->loaded_segment = SIZE_MAX;
 state->hinted_segment = SIZE_MAX;
 state->index.length = end - state->index.start;
 state->index.sample_count = (size_t)((end + aac_frame_samples - 1U) / aac_frame_samples);
 return media_ok;
}
mediastatus aac_open_fragments(aacdemux *state, const mp4_fragments *fragments) {
 state->segment_ends = fragments->ends;
 state->segment_offsets = fragments->offsets;
 state->fragment_config = fragments->config;
 return aac_set_segments(state, fragments->count);
}
static mediastatus aac_load_segment(aacdemux *state, size_t segment) {
 if(in_is_segmented(state->io)) return packet_status(io_view_segment(state->io, segment, &state->segment_data, &state->segment_size));
 const uint64_t offset = state->segment_offsets[segment];
 state->segment_size = (size_t)(state->segment_offsets[segment + 1U] - offset);
 mediastatus status = packet_status(io_view_seek(state->io, offset));
 if(status != media_ok) return status;
 for(size_t filled = 0, box = 0;;) {
  const size_t wanted = box + 16;
  if(wanted > state->segment_size) return invalid_media;
  status = aac_grow_input(state, wanted);
  if(status != media_ok) return status;
  status = packet_status(view_read_exact(state->io, state->input + filled, wanted - filled));
  if(status != media_ok) return status;
  filled = wanted;
  if(!memcmp(state->input + box + 4, "mdat", 4)) {
   state->segment_data = state->input;
   return media_ok;
  }
  const uint32_t size = read_be32(state->input + box);
  if(size < 8) return invalid_media;
  box += size;
 }
}
mediastatus aac_open_segments(aacdemux *state) {
 const uint64_t *end_us = nullptr;
 size_t count = 0, size = 0;
 const uint8_t *data = nullptr;
 mediastatus status = packet_status(io_view_segments(state->io, &end_us, &count));
 if(status != media_ok) return status;
 if(!end_us || !count) return invalid_media;
 status = packet_status(io_view_segment(state->io, SIZE_MAX, &data, &size));
 if(status != media_ok) return status;
 status = mp4_fragment_init(data, size, &state->index, &state->fragment_config);
 if(status != media_ok) return status;
 if(state->index.start) return no_source;
 state->segment_ends = malloc(count * sizeof(*state->segment_ends));
 if(!state->segment_ends) return media_oom;
 uint64_t previous = 0, total = 0;
 for(size_t i = 0; i < count; ++i) {
  uint64_t scaled;
  if(end_us[i] <= previous || ckd_mul(&scaled, end_us[i] - previous, state->index.sample_rate) || ckd_add(&scaled, scaled, UINT64_C(500'000))) return invalid_media;
  const uint64_t length = scaled / UINT64_C(1'000'000);
  if(!length || (i + 1U < count && length % aac_frame_samples != 0) || ckd_add(&total, total, length)) return no_source;
  state->segment_ends[i] = total;
  previous = end_us[i];
 }
 return aac_set_segments(state, count);
}
mediastatus aac_segment_sample(aacdemux *state, uint64_t frame, const uint8_t **data, mp4_sample *entry) {
 const uint64_t sample = frame * aac_frame_samples;
 size_t low = state->loaded_segment;
 if(low >= state->segment_count || sample >= state->segment_ends[low] || (low && sample < state->segment_ends[low - 1U])) {
  low = 0;
  size_t high = state->segment_count;
  while(low < high) {
   const size_t middle = low + (high - low) / 2U;
   if(sample < state->segment_ends[middle]) high = middle;
   else low = middle + 1U;
  }
 }
 const uint64_t start = low == 0 ? 0 : state->segment_ends[low - 1U];
 if(low != state->loaded_segment) {
  mp4_index_clear(&state->fragment);
  state->loaded_segment = SIZE_MAX;
  mediastatus status = aac_load_segment(state, low);
  if(status != media_ok) return status;
  status = mp4_fragment_index(state->segment_data, state->segment_size, &state->fragment_config, start, state->segment_ends[low] - start, &state->fragment);
  if(status != media_ok) return status;
  state->loaded_segment = low;
 }
 *entry = state->fragment.samples[(sample - start) / aac_frame_samples];
 if(!in_is_segmented(state->io)) {
  entry->offset += state->segment_offsets[low];
  return media_ok;
 }
 *data = state->segment_data + entry->offset;
 const size_t next = low + 1;
 if(next < state->segment_count && state->hinted_segment != next && state->segment_ends[low] - sample <= (uint64_t)state->index.sample_rate * 3U) {
  state->hinted_segment = next;
  io_view_prefetch(state->io, next, false);
 }
 return media_ok;
}
