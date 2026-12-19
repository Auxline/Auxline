// SPDX-License-Identifier: Apache-2.0
#include "demux-ops.h"
#include "aac.h"
#include <stdlib.h>
struct MediaDemuxer {
 alignas(max_align_t) const demuxer_ops *ops;
 const media_input *io;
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
mediastatus demux_open(const media_input *io, int64_t want_duration_ms, MediaDemuxer **out) {
 if(want_duration_ms < 0) return invalid_argument;
 *out = nullptr;
 const bool segmented = in_is_segmented(io);
 const demuxer_ops *ops = nullptr;
 demux_source source = {.io = io, .want_duration_ms = want_duration_ms};
 if(segmented) {
  ops = &aac_demuxer_ops;
 } else {
  iorc io_status = io_view_tell(io, &source.origin);
  if(io_status == io_ok) io_status = io_view_size(io, &source.size);
  if(io_status != io_ok) return io_media_status(io_status);
  if(source.size && source.origin > source.size) return invalid_media;
  io_status = io_view_seek(io, source.origin);
  if(io_status != io_ok) return io_media_status(io_status);
  for(size_t index = 0; index < _Countof(k_demuxer_ops); ++index) {
   const demuxer_ops *candidate = k_demuxer_ops[index];
   if(candidate->needs_known_size != (source.size != 0)) continue;
   bool matches = false;
   const mediastatus status = candidate->probe(&source, &matches);
   const iorc restore = io_view_seek(io, source.origin);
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
 demuxer->io = io;
 const mediastatus status = ops->open(&source, demuxer + 1, &demuxer->info);
 if(status != media_ok || !info_valid(&demuxer->info)) {
  if(status != media_ok) ops->close(demuxer + 1);
  const iorc restore = segmented ? io_ok : io_view_seek(io, source.origin);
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
 iorc io_status = media_input_check(demuxer->io);
 if(io_status != io_ok) return io_media_status(io_status);
 const mediastatus status = demuxer->ops->seek(demuxer + 1, sample);
 io_status = media_input_check(demuxer->io);
 if(io_status != io_ok) return io_media_status(io_status);
 return status;
}
mediastatus media_demuxer_next(MediaDemuxer *demuxer, packet_view *packet) {
 iorc io_status = media_input_check(demuxer->io);
 if(io_status != io_ok) {
  *packet = (packet_view){};
  return io_status == io_eof ? invalid_state : io_media_status(io_status);
 }
 const mediastatus status = demuxer->ops->next(demuxer + 1, packet);
 if(status == media_ok) return media_ok;
 *packet = (packet_view){};
 io_status = media_input_check(demuxer->io);
 if(io_status != io_ok) return io_status == io_eof ? invalid_state : io_media_status(io_status);
 return status;
}
