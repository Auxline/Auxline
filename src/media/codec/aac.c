// SPDX-License-Identifier: Apache-2.0
#include "byte-order.h"
#include "aac.h"
#include "aac-segments.h"
#include "pcm-packet.h"
#include "speaker-layout.h"
#include "grow.h"
#include <stdlib.h>
#include <string.h>
static mediastatus aac_mark_end(aac_demuxer_state *state, mediastatus status) {
 if(status == media_cancelled || status == media_timeout) state->io_status = status;
 return status;
}
static mediastatus aac_check_io(aac_demuxer_state *state) {
 if(state->io_status != media_ok) return state->io_status;
 return aac_mark_end(state, packet_status(io_view_check(&state->io)));
}
static mediastatus aac_read_exact(aac_demuxer_state *state, uint8_t *buffer, size_t size) {
 const mediastatus status = aac_check_io(state);
 return status == media_ok ? aac_mark_end(state, packet_status(view_read_exact(&state->io, buffer, size))) : status;
}
static mediastatus aac_seek_io(aac_demuxer_state *state, uint64_t position) {
 const mediastatus status = aac_check_io(state);
 return status == media_ok ? aac_mark_end(state, packet_status(io_view_seek(&state->io, position))) : status;
}
static mediastatus aac_tell_io(aac_demuxer_state *state, uint64_t *position) {
 const mediastatus status = aac_check_io(state);
 return status == media_ok ? aac_mark_end(state, packet_status(io_view_tell(&state->io, position))) : status;
}
static mediastatus aac_grow_samples(aac_demuxer_state *state, size_t needed) {
 if(needed > aac_max_adts) return no_source;
 if(needed <= state->index.sample_capacity) return media_ok;
 mp4_sample *samples = grow_array(state->index.samples, &state->index.sample_capacity, needed, 256, aac_max_adts, sizeof(*samples));
 if(!samples) return media_oom;
 state->index.samples = samples;
 return media_ok;
}
static mediastatus aac_build_adts(aac_demuxer_state *state) {
 uint64_t position = 0;
 bool adts_transport = false;
 mediastatus status;
 if(state->logical_size > 32U * 1024U * 1024U) return no_source;
 status = aac_seek_io(state, 0);
 if(status != media_ok) return status;
 while(position < state->logical_size) {
  uint8_t header[7] = {};
  uint64_t offset = 0;
  if(state->index.sample_count >= aac_max_adts) return no_source;
  status = aac_tell_io(state, &offset);
  if(status != media_ok) return status;
  if(offset != position || offset > state->logical_size || state->logical_size - offset < sizeof(header)) return invalid_media;
  status = aac_read_exact(state, header, sizeof(header));
  if(status != media_ok) return status;
  if(!adts_sync(header)) return invalid_media;
  const adtshdr adts = adts_fields(header);
  if(adts.profile != 2 || adts.frequency >= _Countof(aac_sample_rates) || adts.channels < 1 || adts.channels > aac_ch_max || (header[6] & 3U)) return no_source;
  if(adts.length <= adts.header || (uint64_t)adts.length > state->logical_size - offset) return invalid_media;
  if(!state->index.sample_count) {
   state->index.sample_rate = aac_sample_rates[adts.frequency];
   state->index.channels = adts.channels;
   state->index.config[0] = (uint8_t)((adts.profile << 3) | (adts.frequency >> 1));
   state->index.config[1] = (uint8_t)(((adts.frequency & 1u) << 7) | (adts.channels << 3));
   state->index.config_size = 2;
  } else if(state->index.sample_rate != aac_sample_rates[adts.frequency] || state->index.channels != adts.channels) {
   return no_source;
  }
  status = aac_grow_samples(state, state->index.sample_count + 1u);
  if(status != media_ok) return status;
  state->index.samples[state->index.sample_count++] = (mp4_sample){.offset = offset, .size = adts.length};
  adts_transport = adts_transport || adts.header != 7;
  position = offset + adts.length;
  status = aac_seek_io(state, position);
  if(status != media_ok) return status;
 }
 if(!state->index.sample_count) return invalid_media;
 if(!adts_transport) {
  for(size_t index = 0; index < state->index.sample_count; ++index) {
   state->index.samples[index].offset += 7;
   state->index.samples[index].size -= 7;
  }
 }
 state->index.start = 0;
 state->index.length = (uint64_t)state->index.sample_count * aac_frame_samples;
 state->adts_transport = adts_transport;
 return media_ok;
}
static mediastatus aac_grow_input(aac_demuxer_state *state, size_t needed) {
 if(needed > aac_max_unit) return invalid_media;
 if(needed <= state->input_capacity) return media_ok;
 const size_t capacity = grow_count(state->input_capacity, needed, 1024, aac_max_unit);
 uint8_t *replacement = malloc(capacity);
 if(!replacement) return media_oom;
 free(state->input);
 state->input = replacement;
 state->input_capacity = capacity;
 return media_ok;
}
static mediastatus aac_grow_cache(aac_demuxer_state *state, size_t count) {
 if(count > 96 * aac_frame_samples * 2 - state->cache_values) return invalid_media;
 const size_t needed = state->cache_values + count;
 if(needed <= state->cache_capacity) return media_ok;
 float *cache = grow_array(state->cache, &state->cache_capacity, needed, 1024, 96 * aac_frame_samples * 2, sizeof(*cache));
 if(!cache) return media_oom;
 state->cache = cache;
 return media_ok;
}
static void aac_reset_decoder(aac_demuxer_state *state, uint64_t frame) {
 state->cache_values = 0;
 state->has_cache_start = false;
 state->cache_start = 0;
 free(state->decoder);
 state->decoder = nullptr;
 state->next_frame = frame;
 state->decode_pos = frame * aac_frame_samples;
}
static mediastatus aac_decode_frame(aac_demuxer_state *state) {
 if(state->next_frame >= state->index.sample_count) return invalid_media;
 const aac_lc_config *frame_info;
 size_t input_size = 0;
 const uint8_t *input = nullptr;
 mediastatus status;
 if(state->segment_count) {
  status = aac_segment_sample(state, state->next_frame, &input, &input_size);
  if(status != media_ok) return status;
 } else {
  const mp4_sample sample = state->index.samples[state->next_frame];
  if(!sample.size || sample.size > aac_max_unit || sample.offset > state->logical_size || sample.size > state->logical_size - sample.offset) return invalid_media;
  status = aac_grow_input(state, sample.size);
  if(status != media_ok) return status;
  status = aac_seek_io(state, sample.offset);
  if(status != media_ok) return status;
  status = aac_read_exact(state, state->input, sample.size);
  if(status != media_ok) return status;
  input = state->input;
  input_size = sample.size;
 }
 int16_t pcm[aac_frame_samples * aac_ch_max];
 status = aac_decoder_decode(state, input, input_size, pcm, &frame_info);
 if(status != media_ok) return status;
 if(frame_info->sample_rate != state->index.sample_rate || frame_info->channels != state->index.channels || !frame_info->channel_mask ||
    (state->channel_mask && state->channel_mask != frame_info->channel_mask))
  return no_source;
 if(state->index.channels == 6 && frame_info->channel_mask != 0x003f) return no_source;
 if(state->index.channels > 2 && !state->channel_mask) {
  if(!wave_layout(state->index.channels, frame_info->channel_mask, &state->layout)) return no_source;
 }
 state->channel_mask = frame_info->channel_mask;
 if(state->decode_pos > (uint64_t)INT64_MAX - aac_frame_samples) return invalid_media;
 const int64_t start = (int64_t)state->decode_pos;
 const int64_t first = start > (int64_t)state->index.start ? start : (int64_t)state->index.start;
 const int64_t index_end = (int64_t)(state->index.start + state->index.length);
 const int64_t decoded_end = start + (int64_t)aac_frame_samples;
 state->decode_pos += aac_frame_samples;
 ++state->next_frame;
 const int64_t end = decoded_end < index_end ? decoded_end : index_end;
 if(first >= end) return media_ok;
 const uint64_t relative = (uint64_t)first - state->index.start;
 const uint32_t channels = state->pcm.channels;
 if(!state->has_cache_start) {
  state->cache_start = relative;
  state->has_cache_start = true;
 }
 if(relative != state->cache_start + state->cache_values / channels) return invalid_media;
 const size_t offset = (size_t)(first - start) * state->index.channels;
 const size_t frames = (size_t)(end - first);
 const size_t values = frames * channels;
 status = aac_grow_cache(state, values);
 if(status != media_ok) return status;
 float *converted = state->cache + state->cache_values;
 if(state->index.channels > 2) {
  for(size_t frame = 0; frame < frames; ++frame) {
   float source[aac_ch_max];
   for(uint32_t channel = 0; channel < state->index.channels; ++channel) source[channel] = (float)pcm[offset + frame * state->index.channels + channel];
   if(!downmix_stereo(&state->layout, source, state->index.channels, &converted[frame * 2u], &converted[frame * 2u + 1u])) return invalid_media;
  }
 } else {
  const float scale = !state->pcm.packet ? 1.0f / 32768.0f : 1.0f;
  for(size_t value = 0; value < values; ++value) converted[value] = (float)pcm[offset + value] * scale;
 }
 state->cache_values += values;
 return media_ok;
}
static mediastatus aac_ensure_window(aac_demuxer_state *state, resampler_window range, const float **data) {
 const uint32_t channels = state->pcm.channels;
 uint64_t cache_end;
 if(!state->has_cache_start || range.first < state->cache_start || range.first > state->cache_start + state->cache_values / channels) {
  uint64_t target_sample = state->index.start;
  if(range.first > UINT64_MAX - target_sample) return invalid_media;
  target_sample += range.first;
  const uint64_t frame = target_sample / aac_frame_samples;
  const uint64_t start_frame = frame > 4 ? frame - 4 : 0;
  const uint64_t bounded_frame = start_frame < state->index.sample_count ? start_frame : state->index.sample_count - 1u;
  if(state->has_cache_start || state->next_frame != bounded_frame) aac_reset_decoder(state, bounded_frame);
 }
 for(unsigned budget = 0; !state->has_cache_start || state->cache_start + state->cache_values / channels <= range.last; ++budget) {
  if(budget >= 32) return invalid_media;
  mediastatus status = aac_check_io(state);
  if(status != media_ok) return status;
  status = aac_decode_frame(state);
  if(status != media_ok) return status;
 }
 cache_end = state->cache_start + state->cache_values / channels;
 if(state->cache_start > range.first || range.last >= cache_end) return invalid_media;
 if(range.first > state->cache_start) {
  const uint64_t drop_frames = range.first - state->cache_start;
  if(drop_frames > SIZE_MAX / channels) return invalid_media;
  const size_t drop = (size_t)drop_frames * channels;
  if(drop > state->cache_values) return invalid_media;
  if(drop >= state->cache_values - drop) {
   const size_t remaining = state->cache_values - drop;
   memmove(state->cache, state->cache + drop, remaining * sizeof(*state->cache));
   state->cache_values = remaining;
   state->cache_start = range.first;
  }
 }
 const size_t offset = (size_t)(range.first - state->cache_start) * channels;
 if(!state->cache || offset > state->cache_values || (range.last - range.first + 1u) > (state->cache_values - offset) / channels) return invalid_media;
 *data = state->cache + offset;
 return media_ok;
}
static int aacis_mp4_box(const uint8_t *header) {
 static const uint32_t types[] = {
 UINT32_C(0x66747970), UINT32_C(0x66726565), UINT32_C(0x736b6970), UINT32_C(0x77696465), UINT32_C(0x6d646174), UINT32_C(0x6d6f6f76), UINT32_C(0x6d6f6f66),
 };
 const uint32_t type = read_be32(header + 4);
 for(size_t index = 0; index < _Countof(types); ++index) {
  if(type == types[index]) return 1;
 }
 return 0;
}
static mediastatus aac_probe(const ioref *io, bool *matches) {
 uint8_t header[8] = {};
 iorc io_status;
 *matches = false;
 io_status = view_read_exact(io, header, sizeof(header));
 if(io_status == io_eof) return media_ok;
 if(io_status != io_ok) return packet_status(io_status);
 *matches = aacis_mp4_box(header) || adts_sync(header);
 return media_ok;
}
static void aac_free(aac_demuxer_state *state) {
 free(state->decoder);
 pcm_clear(&state->pcm);
 free(state->cache);
 free(state->input);
 mp4_idx_clear(&state->index);
 mp4_idx_clear(&state->fragment);
 free(state->segment_ends);
}
static mediastatus aac_open(const ioref *io, int64_t, void *opaque, mediainfo *info) {
 aac_demuxer_state *state = opaque;
 uint64_t input_size = 0;
 bool size_known = false;
 uint8_t header[8] = {};
 iorc io_status;
 mediastatus status;
 state->io = *io;
 state->io_status = media_ok;
 if(state->io.segment) {
  status = aac_open_segments(state);
  if(status != media_ok) return status;
  goto configure;
 }
 io_status = io_view_size(&state->io, &input_size, &size_known);
 if(io_status != io_ok) return packet_status(io_status);
 if(!size_known) return no_source;
 state->logical_size = input_size;
 status = aac_seek_io(state, 0);
 if(status != media_ok) return status;
 status = aac_read_exact(state, header, sizeof(header));
 if(status != media_ok) return status;
 if(aacis_mp4_box(header)) {
  status = mp4_idx_read(&state->io, &state->index);
  if(status != media_ok) return status;
 } else if(adts_sync(header)) {
  status = aac_build_adts(state);
  if(status != media_ok) return status;
 } else {
  return no_source;
 }
configure:
 if((state->segment_count == 0 && (!state->index.samples || state->index.sample_capacity < state->index.sample_count)) || !state->index.sample_count || !state->index.sample_rate ||
    !state->index.channels || !state->index.config_size || state->index.config_size > sizeof(state->index.config) || !state->index.length ||
    state->index.start > UINT64_MAX - state->index.length || state->index.start + state->index.length > INT64_MAX ||
    state->index.length > (UINT64_MAX - (state->index.sample_rate - 1u)) / pcm_rate) {
  return invalid_media;
 }
 if(state->index.channels > 6) return no_source;
 const unsigned channels = state->index.channels > 2 ? 2 : state->index.channels;
 state->pcm.output_samples = (state->index.length * pcm_rate + state->index.sample_rate - 1u) / state->index.sample_rate;
 if(state->pcm.output_samples > INT64_MAX) return invalid_media;
 status = pcm_start(&state->pcm, channels, state->index.sample_rate, state->index.length, state->pcm.output_samples);
 if(status != media_ok) return status;
 status = pcm_buffer(state->index.sample_rate != pcm_rate || state->index.channels > 2, state->pcm.channels, &state->pcm.packet);
 if(status != media_ok) return status;
 aac_reset_decoder(state, 0);
 pcm_info_set(info, state->pcm.channels, (int64_t)(state->index.length * 1000u / state->index.sample_rate));
 state->opened = true;
 return media_ok;
}
static void aac_close(void *opaque) {
 aac_demuxer_state *state = opaque;
 if(state->opened && state->io.prefetch_segment) state->io.prefetch_segment(state->io.context, SIZE_MAX, true);
 aac_free(state);
}
static mediastatus aac_seek(void *opaque, uint64_t sample) {
 aac_demuxer_state *state = opaque;
 mediastatus status;
 status = aac_check_io(state);
 if(status != media_ok) return status;
 const uint64_t target = sample < state->pcm.output_samples ? sample : state->pcm.output_samples;
 if(state->io.prefetch_segment && target != state->pcm.position) {
  size_t keep = SIZE_MAX;
  const uint64_t source_sample = target * state->index.sample_rate / pcm_rate;
  const size_t next = state->hinted_segment;
  if(next < state->segment_count && next && source_sample < state->segment_ends[next] &&
     (source_sample >= state->segment_ends[next - 1U] || state->segment_ends[next - 1U] - source_sample <= (uint64_t)state->index.sample_rate * 3U))
   keep = next;
  state->io.prefetch_segment(state->io.context, keep, true);
  state->hinted_segment = keep;
 }
 state->pcm.position = target;
 return media_ok;
}
static mediastatus aac_next_error(aac_demuxer_state *state, mediastatus status) {
 aac_mark_end(state, status);
 return status == media_eof ? invalid_state : status;
}
static mediastatus aac_next(void *opaque, packet_view *packet) {
 aac_demuxer_state *state = opaque;
 resampler_window range = {};
 mediastatus status;
 const float *data;
 status = aac_check_io(state);
 if(status != media_ok) return aac_next_error(state, status);
 if(state->pcm.position > state->pcm.output_samples) return aac_next_error(state, invalid_media);
 if(state->pcm.output_samples == state->pcm.position) return media_eof;
 unsigned count;
 status = pcm_slice(&state->pcm, &range, &count);
 if(status != media_ok) return aac_next_error(state, status);
 status = aac_ensure_window(state, range, &data);
 if(status != media_ok) return aac_next_error(state, status);
 if(!pcm_resample(&state->pcm, &data, range, count)) return aac_next_error(state, decode_failure);
 pcm_finish(&state->pcm, packet, data, count);
 return media_ok;
}
const demuxer_ops aac_demuxer_ops = {
.state_size = sizeof(aac_demuxer_state),
.needs_known_size = true,
.probe = aac_probe,
.open = aac_open,
.close = aac_close,
.seek = aac_seek,
.next = aac_next,
};
