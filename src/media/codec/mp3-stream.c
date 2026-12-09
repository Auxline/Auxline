// SPDX-License-Identifier: Apache-2.0
#include "demux.h"
#include "demux-ops.h"
#include "mp3-stream-decoder.h"
#include "mp3-input.h"
#include "pcm-packet.h"
#include <stdlib.h>
#include <string.h>
static constexpr size_t mp3_src_cap = 4096;
static constexpr size_t mp3_decode_cap = 4096;
typedef struct mp3_stream_state {
 mp3_stream_decoder *decoder;
 MediaResampler *resampler;
 uint64_t source_frames;
 uint64_t buffer_start;
 uint64_t out_pos;
 uint32_t sample_rate;
 uint32_t channels;
 size_t buffer_offset;
 size_t buffer_frames;
 bool eof;
 float source[mp3_src_cap * 2u];
 float *packet;
} mp3_stream_state;
static mediastatus mp3_stream_status(iorc status) { return status <= io_failure ? io_media_status(status) : decode_failure; }
static mediastatus mp3_stream_probe(const ioref *io, bool *matches) { return mp3_probe(io, matches, true); }
static mediastatus mp3_stream_commit(mp3_stream_state *state, size_t samples_read) {
 if(!state->channels || !samples_read || samples_read % state->channels != 0) return invalid_media;
 const size_t frames = samples_read / state->channels;
 if(state->buffer_offset > mp3_src_cap || state->buffer_frames > mp3_src_cap - state->buffer_offset || frames > mp3_src_cap - state->buffer_offset - state->buffer_frames ||
    frames > UINT64_MAX - state->source_frames)
  return invalid_media;
 state->buffer_frames += frames;
 state->source_frames += frames;
 return media_ok;
}
static mediastatus mp3_stream_fill(mp3_stream_state *state) {
 size_t samples_read = 0;
 if(state->eof || !state->channels || state->buffer_frames >= mp3_src_cap || state->buffer_offset > mp3_src_cap || state->buffer_frames > mp3_src_cap - state->buffer_offset)
  return invalid_state;
 size_t tail_frames = mp3_src_cap - state->buffer_offset - state->buffer_frames;
 const size_t total_free_frames = mp3_src_cap - state->buffer_frames;
 size_t sample_capacity = tail_frames * state->channels;
 if(sample_capacity > mp3_decode_cap) sample_capacity = mp3_decode_cap;
 sample_capacity &= ~(size_t)1;
 if(state->buffer_offset && (sample_capacity < 2 || (tail_frames < 1152 && total_free_frames >= 1152))) {
  if(state->buffer_frames) memmove(state->source, state->source + state->buffer_offset * state->channels, state->buffer_frames * state->channels * sizeof(*state->source));
  state->buffer_offset = 0;
  tail_frames = mp3_src_cap - state->buffer_frames;
  sample_capacity = tail_frames * state->channels;
  if(sample_capacity > mp3_decode_cap) sample_capacity = mp3_decode_cap;
  sample_capacity &= ~(size_t)1;
 }
 if(sample_capacity < 2) return invalid_state;
 const size_t destination = (state->buffer_offset + state->buffer_frames) * state->channels;
 const iorc status = mp3_stream_dec_read(state->decoder, state->source + destination, sample_capacity, &samples_read);
 if(status == io_eof) {
  state->eof = true;
  return media_ok;
 }
 if(status != io_ok) return mp3_stream_status(status);
 return mp3_stream_commit(state, samples_read);
}
static void mp3_stream_drop(mp3_stream_state *state) {
 uint64_t first = 0;
 if(state->out_pos <= UINT64_MAX / state->sample_rate) {
  const uint64_t base = state->out_pos * state->sample_rate / pcm_rate;
  first = state->sample_rate == pcm_rate || base < resampler_radius - 1u ? base : base - resampler_radius + 1u;
 }
 if(first <= state->buffer_start) return;
 uint64_t drop_frames = first - state->buffer_start;
 if(drop_frames > state->buffer_frames) drop_frames = state->buffer_frames;
 state->buffer_offset += (size_t)drop_frames;
 state->buffer_start += drop_frames;
 state->buffer_frames -= (size_t)drop_frames;
}
static mediastatus mp3_stream_render(mp3_stream_state *state, packet_view *packet) {
 uint64_t output_total = 0;
 size_t count = framesamples;
 resampler_window range = {};
 if(state->eof) {
  if(state->source_frames > UINT64_MAX / pcm_rate) return invalid_media;
  output_total = state->source_frames * pcm_rate / state->sample_rate;
  if(state->out_pos >= output_total) return media_eof;
  const uint64_t remaining = output_total - state->out_pos;
  if(remaining < count) count = (size_t)remaining;
 }
 if(state->out_pos > UINT64_MAX / state->sample_rate) return invalid_media;
 const mediastatus status = get_window(state->resampler, state->source_frames, state->out_pos, (unsigned)count, &range);
 if(status != media_ok) return state->eof && status == media_busy ? invalid_media : status;
 if(!state->eof && state->sample_rate != pcm_rate) {
  const uint64_t last_base = (state->out_pos + count - 1u) * state->sample_rate / pcm_rate;
  if(last_base > UINT64_MAX - resampler_radius || last_base + resampler_radius >= state->source_frames) return media_busy;
 }
 if(range.first < state->buffer_start || range.last < range.first || range.last - state->buffer_start >= state->buffer_frames) return invalid_media;
 const uint64_t range_frames = range.last - range.first + 1u;
 if(range_frames > SIZE_MAX / state->channels || count > SIZE_MAX / state->channels) return invalid_media;
 const size_t offset = (state->buffer_offset + (size_t)(range.first - state->buffer_start)) * state->channels;
 const float *source = state->source + offset;
 if(!pcm_render(state->resampler, &source, range, state->source_frames, state->channels, state->out_pos, (unsigned)count, state->packet)) return invalid_media;
 if(state->out_pos > (uint64_t)INT64_MAX || count > (uint64_t)INT64_MAX - state->out_pos) return invalid_media;
 pcm_packet(packet, source, state->channels, &state->out_pos, (unsigned)count);
 mp3_stream_drop(state);
 return media_ok;
}
static void mp3_stream_close(void *opaque) {
 mp3_stream_state *state = opaque;
 free(state->decoder);
 resampler_free(state->resampler);
 free(state->packet);
}
static mediastatus mp3_stream_open(const ioref *io, int64_t, void *opaque, mediainfo *info) {
 mp3_stream_state *state = opaque;
 mediastatus status;
 size_t samples_read = 0;
 iorc io_status = mp3_stream_dec_open(io, &state->decoder);
 if(io_status != io_ok) return mp3_stream_status(io_status);
 io_status = mp3_stream_dec_read(state->decoder, state->source, mp3_decode_cap, &samples_read);
 if(io_status != io_ok || !samples_read) return io_status == io_eof ? invalid_media : mp3_stream_status(io_status);
 io_status = mp3_stream_info(state->decoder, &state->sample_rate, &state->channels);
 if(io_status != io_ok || state->sample_rate < 8000 || state->sample_rate > 48000 || (state->channels != 1 && state->channels != 2)) {
  return io_status == io_ok ? no_source : mp3_stream_status(io_status);
 }
 status = resampler_create(state->sample_rate, &state->resampler);
 if(status != media_ok) return status;
 status = mp3_stream_commit(state, samples_read);
 if(status != media_ok) return status;
 status = pcm_buffer(state->sample_rate != pcm_rate, state->channels, &state->packet);
 if(status != media_ok) return status;
 pcm_info_set(info, state->channels, 0);
 return media_ok;
}
static mediastatus mp3_stream_seek(void *opaque, uint64_t) { return !opaque ? invalid_argument : no_source; }
static mediastatus mp3_stream_next(void *opaque, packet_view *packet) {
 mp3_stream_state *state = opaque;
 for(;;) {
  mediastatus status = mp3_stream_render(state, packet);
  if(status != media_busy) return status;
  status = mp3_stream_fill(state);
  if(status != media_ok) return status;
 }
}
const demuxer_ops mp3_stream_ops = {
.state_size = sizeof(mp3_stream_state),
.needs_known_size = false,
.probe = mp3_stream_probe,
.open = mp3_stream_open,
.close = mp3_stream_close,
.seek = mp3_stream_seek,
.next = mp3_stream_next,
};
