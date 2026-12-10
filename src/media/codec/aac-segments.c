// SPDX-License-Identifier: Apache-2.0
#include "aac-segments.h"
#include <stdckdint.h>
#include <stdlib.h>
mediastatus aac_open_segments(aac_demuxer_state *state) {
 const uint64_t *end_us = nullptr;
 size_t count = 0, size = 0;
 const uint8_t *data = nullptr;
 mediastatus status = packet_status(state->io.segments(state->io.context, &end_us, &count));
 if(status != media_ok) return status;
 if(!end_us || !count || count > 4096) return invalid_media;
 status = packet_status(state->io.segment(state->io.context, SIZE_MAX, &data, &size));
 if(status != media_ok) return status;
 status = mp4_fragment_init(data, size, &state->index, &state->fragment_config);
 if(status != media_ok) return status;
 size_t bytes;
 if(ckd_mul(&bytes, count, sizeof(*state->segment_ends))) return media_oom;
 state->segment_ends = malloc(bytes);
 if(!state->segment_ends) return media_oom;
 uint64_t previous = 0, total = 0;
 for(size_t i = 0; i < count; ++i) {
  uint64_t scaled;
  if(end_us[i] <= previous || ckd_mul(&scaled, end_us[i] - previous, state->index.sample_rate) || ckd_add(&scaled, scaled, UINT64_C(500'000))) return invalid_media;
  const uint64_t length = scaled / UINT64_C(1'000'000);
  if(!length || (i + 1U < count && length % aac_frame_samples != 0) || length > UINT64_C(8192) * aac_frame_samples || ckd_add(&total, total, length)) return no_source;
  state->segment_ends[i] = total;
  previous = end_us[i];
 }
 if(total > UINT64_C(414'720'000'000)) return no_source;
 state->segment_count = count;
 state->loaded_segment = SIZE_MAX;
 state->hinted_segment = SIZE_MAX;
 state->index.length = total;
 state->index.sample_count = (size_t)((total + aac_frame_samples - 1U) / aac_frame_samples);
 return media_ok;
}
static void aac_prefetch(aac_demuxer_state *state, uint64_t sample) {
 if(!state->io.prefetch_segment || state->loaded_segment >= state->segment_count || state->loaded_segment + 1U >= state->segment_count ||
    sample >= state->segment_ends[state->loaded_segment])
  return;
 const size_t next = state->loaded_segment + 1U;
 const uint64_t remaining = state->segment_ends[state->loaded_segment] - sample;
 if(state->hinted_segment != next && remaining <= (uint64_t)state->index.sample_rate * 3U) {
  state->hinted_segment = next;
  state->io.prefetch_segment(state->io.context, next, false);
 }
}
mediastatus aac_segment_sample(aac_demuxer_state *state, uint64_t frame, const uint8_t **data, size_t *size) {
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
 if(low == state->segment_count) return invalid_media;
 const uint64_t start = low == 0 ? 0 : state->segment_ends[low - 1U];
 if(low != state->loaded_segment) {
  mp4_idx_clear(&state->fragment);
  state->loaded_segment = SIZE_MAX;
  mediastatus status = packet_status(state->io.segment(state->io.context, low, &state->segment_data, &state->segment_size));
  if(status != media_ok) return status;
  status = mp4_fragment_index(state->segment_data, state->segment_size, &state->fragment_config, start, state->segment_ends[low] - start, &state->fragment);
  if(status != media_ok) return status;
  state->loaded_segment = low;
 }
 const uint64_t local = (sample - start) / aac_frame_samples;
 if(local >= state->fragment.sample_count) return invalid_media;
 const mp4_sample entry = state->fragment.samples[local];
 if(entry.offset > state->segment_size || entry.size > state->segment_size - entry.offset) return invalid_media;
 *data = state->segment_data + entry.offset;
 *size = entry.size;
 aac_prefetch(state, sample);
 return media_ok;
}
