// SPDX-License-Identifier: Apache-2.0
#include "demux.h"
#include "demux-ops.h"
#include "mp3-state.h"
#include <stdlib.h>
#include <string.h>
static bool mpeg_header(const uint8_t *header, bool stream) {
 const unsigned version = (header[1] >> 3u) & 3u;
 const unsigned layer = (header[1] >> 1u) & 3u;
 const unsigned bitrate = (header[2] >> 4u) & 15u;
 const unsigned sample_rate = (header[2] >> 2u) & 3u;
 return header[0] == UINT8_C(0xff) && (header[1] & UINT8_C(0xe0)) == UINT8_C(0xe0) && version != 1 && (stream ? layer == 1 : layer != 0) && bitrate != 15 && sample_rate != 3;
}
mediastatus mp3_probe(const demux_source *source, bool *matches) {
 *matches = false;
 const bool stream = !source->size;
 const uint64_t remaining = stream ? UINT64_MAX : source->size - source->origin;
 if(remaining < 4) return media_ok;
 uint8_t header[10] = {};
 iorc status = view_read_exact(source->io, header, 4);
 if(status == io_eof) return media_ok;
 if(status != io_ok) return io_media_status(status);
 if(memcmp(header, "ID3", 3)) {
  *matches = mpeg_header(header, stream);
  return media_ok;
 }
 if(remaining < sizeof(header)) return media_ok;
 status = view_read_exact(source->io, header + 4u, sizeof(header) - 4u);
 if(status == io_eof) return media_ok;
 if(status != io_ok) return io_media_status(status);
 *matches = header[3] >= 2 && header[3] <= 4 && header[4] != UINT8_C(0xff);
 return media_ok;
}
static void mp3_close(void *opaque) {
 MediaMp3Decoder *decoder = opaque;
 free(decoder->frame_index);
 free(decoder->cache);
 pcm_clear(&decoder->cursor);
}
static mediastatus mp3_seek(void *opaque, uint64_t sample) {
 MediaMp3Decoder *decoder = opaque;
 if(sample > decoder->cursor.output_samples) return invalid_argument;
 decoder->cursor.position = sample;
 return media_ok;
}
static mediastatus mp3_next(void *opaque, packet_view *packet) {
 MediaMp3Decoder *decoder = opaque;
 resampler_window range = {};
 const float *data;
 unsigned count;
 mediastatus status = pcm_slice(&decoder->cursor, &range, &count);
 if(status != media_ok) return status;
 status = mp3_decoder_ensure(decoder, range, &data);
 if(status != media_ok) return status;
 pcm_finish(&decoder->cursor, packet, data, range, count);
 return media_ok;
}
const demuxer_ops mp3_demuxer_ops = {
.state_size = sizeof(MediaMp3Decoder),
.needs_known_size = true,
.probe = mp3_probe,
.open = mp3_open,
.close = mp3_close,
.seek = mp3_seek,
.next = mp3_next,
};
