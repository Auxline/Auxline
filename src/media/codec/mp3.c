// SPDX-License-Identifier: Apache-2.0
#include "demux.h"
#include "demux-ops.h"
#include "mp3-decoder.h"
#include "mp3-input.h"
#include "pcm-packet.h"
#include <stdlib.h>
#include <string.h>
typedef struct mp3_demuxer_state {
 MediaMp3Decoder *decoder;
 pcm_cursor pcm;
} mp3_demuxer_state;
static bool mpeg_header(const uint8_t *header, bool stream) {
 const unsigned version = (header[1] >> 3u) & 3u;
 const unsigned layer = (header[1] >> 1u) & 3u;
 const unsigned bitrate = (header[2] >> 4u) & 15u;
 const unsigned sample_rate = (header[2] >> 2u) & 3u;
 return header[0] == UINT8_C(0xff) && (header[1] & UINT8_C(0xe0)) == UINT8_C(0xe0) && version != 1 && (stream ? layer == 1 : layer != 0) && bitrate != 15 && sample_rate != 3;
}
mediastatus mp3_probe(const ioref *io, bool *matches, bool stream) {
 *matches = false;
 uint64_t remaining = UINT64_MAX;
 if(!stream) {
  uint64_t position = 0, size = 0;
  bool known = false;
  iorc status = io_view_tell(io, &position);
  if(status != io_ok) return io_media_status(status);
  status = io_view_size(io, &size, &known);
  if(status != io_ok) return io_media_status(status);
  if(!known) return no_source;
  if(position > size) return invalid_media;
  remaining = size - position;
 }
 if(remaining < 4) return media_ok;
 uint8_t header[10] = {};
 iorc status = view_read_exact(io, header, 4);
 if(status == io_eof) return media_ok;
 if(status != io_ok) return io_media_status(status);
 if(memcmp(header, "ID3", 3)) {
  *matches = mpeg_header(header, stream);
  return media_ok;
 }
 if(remaining < sizeof(header)) return media_ok;
 status = view_read_exact(io, header + 4u, sizeof(header) - 4u);
 if(status == io_eof) return media_ok;
 if(status != io_ok) return io_media_status(status);
 *matches = header[3] >= 2 && header[3] <= 4 && header[4] != UINT8_C(0xff);
 return media_ok;
}
static mediastatus probe(const ioref *io, bool *matches) { return mp3_probe(io, matches, false); }
static void mp3_close(void *opaque) {
 mp3_demuxer_state *state = opaque;
 mp3_decoder_close(state->decoder);
 pcm_clear(&state->pcm);
}
static mediastatus mp3_open(const ioref *io, int64_t want_duration_ms, void *opaque, mediainfo *info) {
 mp3_demuxer_state *state = opaque;
 pcm_info source = {};
 mediastatus status;
 status = mp3_open_view(io, want_duration_ms, &state->decoder, &source);
 if(status != media_ok) return status;
 if(!source.source_samples || !source.output_samples || source.source_samples > UINT64_C(414'720'000'000) || source.output_samples > UINT64_C(414'720'000'000) ||
    source.output_samples > INT64_MAX || source.duration_ms > INT64_MAX || source.sample_rate < 8000 || source.sample_rate > 192'000 || !source.channels || source.channels > 2) {
  return no_source;
 }
 status = pcm_start(&state->pcm, source.channels, source.sample_rate, source.source_samples, source.output_samples);
 if(status != media_ok) return status;
 status = pcm_buffer(!source.pcm_normalized, source.channels, &state->pcm.packet);
 if(status != media_ok) return status;
 pcm_info_set(info, source.channels, (int64_t)source.duration_ms);
 return media_ok;
}
static mediastatus mp3_seek(void *opaque, uint64_t sample) {
 mp3_demuxer_state *state = opaque;
 if(sample > state->pcm.output_samples) return invalid_argument;
 state->pcm.position = sample;
 return media_ok;
}
static mediastatus mp3_next(void *opaque, packet_view *packet) {
 mp3_demuxer_state *state = opaque;
 resampler_window range = {};
 const float *data = nullptr;
 mediastatus status;
 if(state->pcm.position >= state->pcm.output_samples) return media_eof;
 unsigned count;
 status = pcm_slice(&state->pcm, &range, &count);
 if(status != media_ok) return status;
 status = mp3_decoder_ensure(state->decoder, range.first, range.last, &data);
 if(status != media_ok) return status;
 if(!pcm_resample(&state->pcm, &data, range, count)) return invalid_media;
 pcm_finish(&state->pcm, packet, data, count);
 return media_ok;
}
const demuxer_ops mp3_demuxer_ops = {
.state_size = sizeof(mp3_demuxer_state),
.needs_known_size = true,
.probe = probe,
.open = mp3_open,
.close = mp3_close,
.seek = mp3_seek,
.next = mp3_next,
};
