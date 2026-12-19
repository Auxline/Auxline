// SPDX-License-Identifier: Apache-2.0
#include "demux.h"
#include "demux-ops.h"
#include "mp3-stream-decoder.h"
#include "pcm-packet.h"
#include <string.h>
static constexpr size_t mp3_src_cap = 4096;
static_assert(mp3_src_cap >= mp3_frame_max + framesamples + resampler_taps);
typedef struct mp3_stream_state {
 mp3_stream_decoder decoder;
 pcm_cursor pcm;
 size_t buffered;
 float source[mp3_src_cap * 2u];
} mp3_stream_state;
static void mp3_stream_close(void *opaque) {
 mp3_stream_state *state = opaque;
 pcm_clear(&state->pcm);
}
static mediastatus mp3_stream_open(const demux_source *source, void *opaque, mediainfo *info) {
 mp3_stream_state *state = opaque;
 state->decoder.io = source->io;
 l3_init(&state->decoder.layer3);
 const iorc status = mp3_stream_dec_read(&state->decoder, state->source, &state->buffered);
 if(status != io_ok) return packet_status(status);
 const mediastatus started = pcm_start(&state->pcm, state->decoder.channels, state->decoder.sample_rate, 0);
 if(started != media_ok) return started;
 state->pcm.input_samples = state->buffered;
 pcm_info_set(info, state->pcm.channels, 0);
 return media_ok;
}
static mediastatus mp3_stream_seek(void *, uint64_t) { return no_source; }
static mediastatus mp3_stream_next(void *opaque, packet_view *packet) {
 mp3_stream_state *state = opaque;
 pcm_cursor *pcm = &state->pcm;
 for(;;) {
  resampler_window range;
  unsigned count;
  const mediastatus status = pcm_slice(pcm, &range, &count);
  if(status != media_ok) return status;
  const uint64_t start = pcm->input_samples - state->buffered;
  const size_t skip = (size_t)(range.first - start);
  const float *samples = state->source + skip * pcm->channels;
  if(range.last < pcm->input_samples) {
   pcm_finish(pcm, packet, samples, range, count);
   return media_ok;
  }
  if(mp3_src_cap - state->buffered < mp3_frame_max) {
   state->buffered -= skip;
   if(state->buffered) memmove(state->source, samples, state->buffered * pcm->channels * sizeof(*samples));
  }
  size_t frames;
  const iorc io_status = mp3_stream_dec_read(&state->decoder, state->source + state->buffered * pcm->channels, &frames);
  if(io_status == io_eof) {
   pcm->output_samples = pcm->input_samples * pcm_rate / state->decoder.sample_rate;
   continue;
  }
  if(io_status != io_ok) return io_media_status(io_status);
  state->buffered += frames;
  pcm->input_samples += frames;
 }
}
const demuxer_ops mp3_stream_ops = {
.state_size = sizeof(mp3_stream_state),
.needs_known_size = false,
.probe = mp3_probe,
.open = mp3_stream_open,
.close = mp3_stream_close,
.seek = mp3_stream_seek,
.next = mp3_stream_next,
};
