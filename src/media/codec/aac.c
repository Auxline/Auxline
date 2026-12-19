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
 return aac_mark_end(state, packet_status(media_input_check(state->io)));
}
static mediastatus aac_read_exact(aac_demuxer_state *state, uint8_t *buffer, size_t size) {
 const mediastatus status = aac_check_io(state);
 return status == media_ok ? aac_mark_end(state, packet_status(view_read_exact(state->io, buffer, size))) : status;
}
static mediastatus aac_seek_io(aac_demuxer_state *state, uint64_t position) {
 const mediastatus status = aac_check_io(state);
 return status == media_ok ? aac_mark_end(state, packet_status(io_view_seek(state->io, position))) : status;
}
static mediastatus aac_tell_io(aac_demuxer_state *state, uint64_t *position) {
 const mediastatus status = aac_check_io(state);
 return status == media_ok ? aac_mark_end(state, packet_status(io_view_tell(state->io, position))) : status;
}
static mediastatus aac_grow_samples(aac_demuxer_state *state, size_t needed) {
 if(needed <= state->index.sample_capacity) return media_ok;
 mp4_sample *samples = grow_array(state->index.samples, &state->index.sample_capacity, needed, 256, SIZE_MAX, sizeof(*samples));
 if(!samples) return media_oom;
 state->index.samples = samples;
 return media_ok;
}
typedef struct adtshdr { unsigned profile, frequency, channels, header, length; } adtshdr;
static bool adts_sync(const uint8_t *bytes) { return bytes[0] == 0xff && (bytes[1] & 0xf6U) == 0xf0; }
static adtshdr adts_fields(const uint8_t *bytes) {
 return (adtshdr){.profile = (bytes[2] >> 6U) + 1U,
                  .frequency = (bytes[2] >> 2U) & 15U,
                  .channels = ((bytes[2] & 1U) << 2U) | (bytes[3] >> 6U),
                  .header = bytes[1] & 1U ? 7 : 9,
                  .length = ((bytes[3] & 3U) << 11U) | ((unsigned)bytes[4] << 3U) | (bytes[5] >> 5U)};
}
static mediastatus aac_build_adts(aac_demuxer_state *state) {
 uint64_t position = 0;
 mediastatus status;
 status = aac_seek_io(state, 0);
 if(status != media_ok) return status;
 while(position < state->logical_size) {
  uint8_t header[7] = {};
  uint64_t offset = 0;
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
  state->index.samples[state->index.sample_count++] = (mp4_sample){.offset = offset + adts.header, .size = adts.length - adts.header};
  position = offset + adts.length;
  status = aac_seek_io(state, position);
  if(status != media_ok) return status;
 }
 if(!state->index.sample_count) return invalid_media;
 state->index.start = 0;
 state->index.length = (uint64_t)state->index.sample_count * aac_frame_samples;
 return media_ok;
}
static mediastatus aac_grow_input(aac_demuxer_state *state, size_t needed) {
 if(needed <= state->input_capacity) return media_ok;
 uint8_t *replacement = grow_array(state->input, &state->input_capacity, needed, 1024, SIZE_MAX, 1);
 if(!replacement) return media_oom;
 state->input = replacement;
 return media_ok;
}
static mediastatus aac_grow_cache(aac_demuxer_state *state, size_t count) {
 const size_t needed = state->cache_values + count;
 if(needed <= state->cache_capacity) return media_ok;
 float *cache = grow_array(state->cache, &state->cache_capacity, needed, 1024, SIZE_MAX, sizeof(*cache));
 if(!cache) return media_oom;
 state->cache = cache;
 return media_ok;
}
static void aac_reset_decoder(aac_demuxer_state *state, uint64_t frame) {
 state->cache_values = 0;
 free(state->decoder);
 state->decoder = nullptr;
 state->next_frame = frame;
}
static mediastatus aac_decode_frame(aac_demuxer_state *state) {
 if(state->next_frame >= state->index.sample_count) return invalid_media;
 size_t input_size = 0;
 const uint8_t *input = nullptr;
 mediastatus status;
 if(state->segment_count) {
  status = aac_segment_sample(state, state->next_frame, &input, &input_size);
  if(status != media_ok) return status;
 } else {
  const mp4_sample sample = state->index.samples[state->next_frame];
  if(!sample.size || sample.offset > state->logical_size || sample.size > state->logical_size - sample.offset) return invalid_media;
  status = aac_grow_input(state, sample.size);
  if(status != media_ok) return status;
  status = aac_seek_io(state, sample.offset);
  if(status != media_ok) return status;
  status = aac_read_exact(state, state->input, sample.size);
  if(status != media_ok) return status;
  input = state->input;
  input_size = sample.size;
 }
 if(!input_size) return invalid_argument;
 if(!state->decoder) {
  aac_lc_config format;
  status = aac_lc_asc(state->index.config, state->index.config_size, &format);
  if(status != media_ok) return status;
  state->decoder = aac_lc_create(&format);
  if(!state->decoder) return media_oom;
 }
 int16_t pcm[aac_frame_samples * aac_ch_max];
 status = aac_lc_decode(state->decoder, input, input_size, pcm);
 if(status != media_ok) return status;
 const aac_lc_config *format = aac_lc_format(state->decoder);
 if(format->sample_rate != state->index.sample_rate || format->channels != state->index.channels) return no_source;
 const uint64_t start = state->next_frame++ * aac_frame_samples;
 const uint64_t first = start > state->index.start ? start : state->index.start;
 const uint64_t index_end = state->index.start + state->index.length;
 const uint64_t decoded_end = start + aac_frame_samples;
 const uint64_t end = decoded_end < index_end ? decoded_end : index_end;
 if(first >= end) return media_ok;
 const uint64_t relative = first - state->index.start;
 const uint32_t channels = state->pcm.channels;
 if(!state->cache_values) state->cache_start = relative;
 else if(relative != state->cache_start + state->cache_values / channels) return invalid_media;
 const size_t offset = (size_t)(first - start) * state->index.channels;
 const size_t frames = (size_t)(end - first);
 const size_t values = frames * channels;
 status = aac_grow_cache(state, values);
 if(status != media_ok) return status;
 float *converted = state->cache + state->cache_values;
 if(state->index.channels > 2) {
  downmix_aac(converted, pcm + offset, frames, state->index.channels);
 } else {
  const float scale = !state->pcm.packet ? 1.0f / 32768.0f : 1.0f;
  for(size_t value = 0; value < values; ++value) converted[value] = (float)pcm[offset + value] * scale;
 }
 state->cache_values += values;
 return media_ok;
}
static mediastatus aac_ensure_window(aac_demuxer_state *state, resampler_window range, const float **data) {
 const uint32_t channels = state->pcm.channels;
 if(!state->cache_values || range.first < state->cache_start || range.first > state->cache_start + state->cache_values / channels) {
  const uint64_t frame = (state->index.start + range.first) / aac_frame_samples;
  const uint64_t start_frame = frame > 4 ? frame - 4 : 0;
  const uint64_t bounded_frame = start_frame < state->index.sample_count ? start_frame : state->index.sample_count - 1u;
  if(state->cache_values || state->next_frame != bounded_frame) aac_reset_decoder(state, bounded_frame);
 }
 while(!state->cache_values || state->cache_start + state->cache_values / channels <= range.last) {
  mediastatus status = aac_check_io(state);
  if(status != media_ok) return status;
  status = aac_decode_frame(state);
  if(status != media_ok) return status;
 }
 if(state->cache_start > range.first) return invalid_media;
 size_t offset = (size_t)(range.first - state->cache_start) * channels;
 const size_t remaining = state->cache_values - offset;
 if(offset >= remaining) {
  memmove(state->cache, state->cache + offset, remaining * sizeof(*state->cache));
  state->cache_values = remaining;
  state->cache_start = range.first;
  offset = 0;
 }
 *data = state->cache + offset;
 return media_ok;
}
static bool aac_mp4_box(const uint8_t *header) {
 static const uint32_t types[] = {
 UINT32_C(0x66747970), UINT32_C(0x66726565), UINT32_C(0x736b6970), UINT32_C(0x77696465), UINT32_C(0x6d646174), UINT32_C(0x6d6f6f76), UINT32_C(0x6d6f6f66),
 };
 const uint32_t type = read_be32(header + 4);
 for(size_t index = 0; index < _Countof(types); ++index) {
  if(type == types[index]) return true;
 }
 return false;
}
static mediastatus aac_probe(const demux_source *source, bool *matches) {
 uint8_t header[8] = {};
 *matches = false;
 const iorc io_status = view_read_exact(source->io, header, sizeof(header));
 if(io_status == io_eof) return media_ok;
 if(io_status != io_ok) return packet_status(io_status);
 *matches = aac_mp4_box(header) || adts_sync(header);
 return media_ok;
}
static void aac_close(void *opaque) {
 aac_demuxer_state *state = opaque;
 if(state->opened && state->segment_count) io_view_prefetch(state->io, SIZE_MAX, true);
 free(state->decoder);
 pcm_clear(&state->pcm);
 free(state->cache);
 free(state->input);
 mp4_idx_clear(&state->index);
 mp4_idx_clear(&state->fragment);
 free(state->segment_ends);
}
static mediastatus aac_index(aac_demuxer_state *state) {
 if(in_is_segmented(state->io)) return aac_open_segments(state);
 mediastatus status = aac_seek_io(state, 0);
 if(status != media_ok) return status;
 uint8_t header[8];
 status = aac_read_exact(state, header, sizeof(header));
 if(status != media_ok) return status;
 if(aac_mp4_box(header)) return mp4_idx_read(state->io, state->logical_size, &state->index);
 return adts_sync(header) ? aac_build_adts(state) : no_source;
}
static mediastatus aac_open(const demux_source *source, void *opaque, mediainfo *info) {
 aac_demuxer_state *state = opaque;
 state->io = source->io;
 state->logical_size = source->size;
 state->io_status = media_ok;
 mediastatus status = aac_index(state);
 if(status != media_ok) return status;
 if((state->segment_count == 0 && (!state->index.samples || state->index.sample_capacity < state->index.sample_count)) || !state->index.sample_count || !state->index.sample_rate ||
    !state->index.channels || !state->index.config_size || state->index.config_size > sizeof(state->index.config) || !state->index.length ||
    state->index.start > UINT64_MAX - state->index.length || state->index.start + state->index.length > INT64_MAX ||
    state->index.length > (UINT64_MAX - (state->index.sample_rate - 1u)) / pcm_rate) {
  return invalid_media;
 }
 if(state->index.channels > aac_ch_max) return no_source;
 status = pcm_start(&state->pcm, state->index.channels, state->index.sample_rate, state->index.length);
 if(status != media_ok) return status;
 pcm_info_set(info, state->pcm.channels, (int64_t)(state->index.length * 1000u / state->index.sample_rate));
 state->opened = true;
 return media_ok;
}
static mediastatus aac_seek(void *opaque, uint64_t sample) {
 aac_demuxer_state *state = opaque;
 const mediastatus status = aac_check_io(state);
 if(status != media_ok) return status;
 const uint64_t target = sample < state->pcm.output_samples ? sample : state->pcm.output_samples;
 if(state->segment_count && target != state->pcm.position) {
  size_t keep = SIZE_MAX;
  const uint64_t source_sample = target * state->index.sample_rate / pcm_rate;
  const size_t next = state->hinted_segment;
  if(next < state->segment_count && next && source_sample < state->segment_ends[next] &&
     (source_sample >= state->segment_ends[next - 1U] || state->segment_ends[next - 1U] - source_sample <= (uint64_t)state->index.sample_rate * 3U))
   keep = next;
  io_view_prefetch(state->io, keep, true);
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
 const float *data;
 mediastatus status = aac_check_io(state);
 if(status != media_ok) return aac_next_error(state, status);
 unsigned count;
 status = pcm_slice(&state->pcm, &range, &count);
 if(status != media_ok) return status;
 status = aac_ensure_window(state, range, &data);
 if(status != media_ok) return aac_next_error(state, status);
 pcm_finish(&state->pcm, packet, data, range, count);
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
