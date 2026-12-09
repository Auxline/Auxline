// SPDX-License-Identifier: Apache-2.0
#include "demux-ops.h"
#include "aac.h"
#include <stdlib.h>
struct MediaDemuxer {
 alignas(max_align_t) const demuxer_ops *ops;
 ioref io;
 mediainfo info;
};
static const demuxer_ops *const k_demuxer_ops[] = {
&webm_demuxer_ops,
&mp3_demuxer_ops,
&mp3_stream_ops,
&aac_demuxer_ops,
};
static bool info_valid(const mediainfo *info) {
 if((info->codec != codec_opus && info->codec != codec_pcm_f32) || !info->channels || info->channels > 8) return false;
 if(info->codec != codec_opus && info->mapping_family) return false;
 if(info->mapping_family == 1 && (!info->opus_streams || info->coupled_streams > info->opus_streams || info->opus_streams + info->coupled_streams > info->channels)) return false;
 return true;
}
static bool packet_valid(const mediainfo *info, const packet_view *packet) {
 if(packet->format != info->codec || !packet->size_bytes || !packet->data) return false;
 if(packet->format == codec_opus) return true;
 const size_t stride = (size_t)info->channels * sizeof(float);
 return packet->size_bytes % stride == 0;
}
static mediastatus check_input(const ioref *io, bool needs_known_size, uint64_t *origin) {
 uint64_t size;
 const mediastatus status = needs_known_size ? io_known_span(io, origin, &size, false) : io_media_status(io_view_tell(io, origin));
 return status == media_ok ? io_media_status(io_view_seek(io, *origin)) : status;
}
mediastatus demux_open(const ioref *io, int64_t want_duration_ms, MediaDemuxer **out) {
 if(want_duration_ms < 0) return invalid_argument;
 *out = nullptr;
 const bool segmented = io->segments != nullptr;
 const demuxer_ops *ops = nullptr;
 uint64_t origin = 0;
 if(segmented) {
  ops = &aac_demuxer_ops;
 } else {
  for(size_t index = 0; index < _Countof(k_demuxer_ops); ++index) {
   const demuxer_ops *candidate = k_demuxer_ops[index];
   mediastatus status = check_input(io, candidate->needs_known_size, &origin);
   if(status == no_source) continue;
   if(status != media_ok) return status;
   bool matches = false;
   status = candidate->probe(io, &matches);
   const iorc restore = io_view_seek(io, origin);
   if(restore != io_ok) return io_media_status(restore);
   if(status != media_ok) return status;
   if(matches) {
    ops = candidate;
    break;
   }
  }
  if(!ops) return no_source;
 }
 MediaDemuxer *demuxer = calloc(1, sizeof(*demuxer) + ops->state_size);
 if(!demuxer) return media_oom;
 demuxer->ops = ops;
 demuxer->io = *io;
 const mediastatus status = ops->open(&demuxer->io, want_duration_ms, demuxer + 1, &demuxer->info);
 if(status != media_ok || !info_valid(&demuxer->info)) {
  if(status != media_ok) ops->close(demuxer + 1);
  const iorc restore = segmented ? io_ok : io_view_seek(io, origin);
  if(status == media_ok) ops->close(demuxer + 1);
  free(demuxer);
  if(restore != io_ok) return io_media_status(restore);
  return status == media_ok ? invalid_media : status;
 }
 *out = demuxer;
 return media_ok;
}
void media_demuxer_close(MediaDemuxer *demuxer) {
 if(!demuxer) return;
 demuxer->ops->close(demuxer + 1);
 free(demuxer);
}
const mediainfo *demuxer_get_info(const MediaDemuxer *demuxer) { return &demuxer->info; }
mediastatus media_demuxer_seek(MediaDemuxer *demuxer, uint64_t sample) {
 iorc io_status = io_view_check(&demuxer->io);
 if(io_status != io_ok) return io_media_status(io_status);
 const mediastatus status = demuxer->ops->seek(demuxer + 1, sample);
 io_status = io_view_check(&demuxer->io);
 if(io_status != io_ok) return io_media_status(io_status);
 return status;
}
mediastatus media_demuxer_next(MediaDemuxer *demuxer, packet_view *packet) {
 iorc io_status = io_view_check(&demuxer->io);
 if(io_status != io_ok) {
  *packet = (packet_view){};
  return io_status == io_eof ? invalid_state : io_media_status(io_status);
 }
 const mediastatus status = demuxer->ops->next(demuxer + 1, packet);
 if(status == media_ok && packet_valid(&demuxer->info, packet)) return media_ok;
 *packet = (packet_view){};
 if(status == media_ok) return invalid_media;
 io_status = io_view_check(&demuxer->io);
 if(io_status != io_ok) return io_status == io_eof ? invalid_state : io_media_status(io_status);
 return status;
}
