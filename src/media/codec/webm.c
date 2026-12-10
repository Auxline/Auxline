// SPDX-License-Identifier: Apache-2.0
#include "demux-ops.h"
#include "ebml.h"
#include "webm-packets.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
mediastatus webm_ns_to_samples(uint64_t nanoseconds, uint64_t *samples) {
 *samples = 0;
 if(nanoseconds > UINT64_C(1'000'000'000)) return no_source;
 *samples = (uint64_t)llroundl((long double)nanoseconds * 48000.0L / 1000000000.0L);
 return media_ok;
}
static uint64_t webm_clamp_u64(const long double value) {
 if(!isfinite(value) || value <= 0.0L) return 0;
 if(value >= (long double)UINT64_MAX) return UINT64_MAX;
 return (uint64_t)value;
}
static mediastatus webm_seek(void *state, uint64_t sample) {
 WebmDemuxer *demuxer = state;
 mediastatus status = media_ok;
 if(!sample && demuxer->start_pos) return media_ok;
 const bool past_seen = sample > demuxer->seen_through;
 demuxer->start_pos = 0;
 webm_clear_pending(demuxer);
 demuxer->has_anchor = 0;
 demuxer->has_last_pts = 0;
 demuxer->cluster_end = 0;
 demuxer->has_cluster_ts = 0;
 demuxer->cluster_unknown = 0;
 if(!sample) return webm_cursor_seek(demuxer, demuxer->first_cluster);
 const uint64_t before = sample > demuxer->preroll ? sample - demuxer->preroll : 0;
 const long double origin = demuxer->has_origin ? (long double)demuxer->origin_sample : 0.0L;
 const long double out_target_samples = (long double)before + origin;
 const long double seen_target_samples = out_target_samples + (demuxer->codec_delay_ns != 0 ? 0.0L : (long double)demuxer->delay);
 const long double seen_target_ns = seen_target_samples * 1000000000.0L / 48000.0L;
 const uint64_t target_ns = webm_clamp_u64(seen_target_ns);
 if(!demuxer->cues_loaded && past_seen) {
  status = webm_load_cues(demuxer);
  if(status != media_ok) return status;
 }
 observed_cue selected = {};
 int has_selected = 0;
 observed_cue known = {};
 const bool has_known = cue_anchor(&demuxer->observed, target_ns, &known);
 if(demuxer->cues_use_pts) {
  observed_cue *anchor = webm_cue_anchor(demuxer, target_ns);
  if(anchor) {
   selected = *anchor;
   has_selected = 1;
  }
 } else if(demuxer->cue_count) {
  const uint64_t idx_preroll = has_known && demuxer->preroll < 12000 ? 12000 : demuxer->preroll;
  const uint64_t indexed_before = sample > idx_preroll ? sample - idx_preroll : 0;
  const long double idx_target_ns = seen_target_ns - (long double)(before - indexed_before) * 1000000000.0L / 48000.0L;
  status = webm_valid_cue(demuxer, webm_clamp_u64(idx_target_ns + (long double)demuxer->codec_delay_ns), webm_clamp_u64(idx_target_ns),
                          has_known && !past_seen ? known.position : 0, &selected, &has_selected);
  if(status != media_ok) return status;
 }
 if(has_known && (!has_selected || known.time_ns > selected.time_ns || (known.time_ns == selected.time_ns && known.position < selected.position))) {
  selected.time_ns = known.time_ns;
  selected.position = known.position;
  has_selected = 1;
 }
 return webm_cursor_seek(demuxer, has_selected ? selected.position : demuxer->first_cluster);
}
static mediastatus webm_open(const ioref *io, int64_t, void *state, mediainfo *info) {
 WebmDemuxer *demuxer = state;
 mediastatus status = io_known_span(io, &demuxer->position, &demuxer->size, true);
 if(status != media_ok) return status;
 demuxer->io = *io;
 demuxer->scale_ns = webm_tick_ns;
 demuxer->preroll = 3840;
 demuxer->max_size_len = 8;
 demuxer->lacing = 1;
 status = webm_read_header(demuxer, &demuxer->max_size_len);
 if(status != media_ok) return status;
 for(unsigned index = 0; index < 32 && demuxer->position < demuxer->size; ++index) {
  ebml_element entry = {};
  status = webm_element(demuxer, demuxer->size, &entry);
  if(status != media_ok) return status;
  if(entry.id == UINT32_C(0x18538067)) {
   demuxer->segment_start = entry.data;
   demuxer->segment_end = entry.end;
   break;
  }
  if(entry.unknown) break;
  status = webm_cursor_seek(demuxer, entry.end);
  if(status != media_ok) return status;
 }
 if(!demuxer->segment_end) return invalid_media;
 for(unsigned index = 0; index < 4096 && demuxer->position < demuxer->segment_end; ++index) {
  ebml_element entry = {};
  status = webm_element(demuxer, demuxer->segment_end, &entry);
  if(status != media_ok) return status;
  if(entry.id == webm_cluster_id) {
   demuxer->first_cluster = entry.header;
   webm_enter_cluster(demuxer, &entry);
   break;
  }
  if(entry.unknown) return invalid_media;
  switch(entry.id) {
  case UINT32_C(0x1549a966): status = webm_parse_info(demuxer, &entry); break;
  case UINT32_C(0x1654ae6b): status = webm_parse_tracks(demuxer, &entry, info); break;
  case UINT32_C(0x114d9b74): status = webm_parse_seekhead(demuxer, &entry); break;
  case webm_cues_id:
   demuxer->cues_offset = entry.header;
   demuxer->has_cues_offset = 1;
   break;
  }
  if(status != media_ok) return status;
  status = webm_cursor_seek(demuxer, entry.end);
  if(status != media_ok) return status;
 }
 if(!demuxer->first_cluster || !demuxer->track) return no_source;
 status = webm_fill_pending(demuxer);
 if(status != media_ok) return status;
 if(!demuxer->pending_head || !demuxer->has_origin) return invalid_media;
 {
  const long double milliseconds = (long double)demuxer->duration_ticks * (long double)demuxer->scale_ns / 1000000.0L - (long double)demuxer->origin_sample / 48.0L;
  if(demuxer->duration_ticks > 0.0 && isfinite(milliseconds) && milliseconds > 0.0L && milliseconds <= 8640000000.0L) info->duration_ms = (int64_t)llroundl(milliseconds);
 }
 demuxer->start_pos = 1;
 return media_ok;
}
static void webm_close(void *state) {
 WebmDemuxer *demuxer = state;
 webm_clear_pending(demuxer);
 free(demuxer->block);
 free(demuxer->cues);
 free(demuxer->prev_track_nums);
 free(demuxer->observed.entries);
}
static mediastatus webm_probe(const ioref *io, bool *matches) {
 WebmDemuxer probe = {};
 *matches = false;
 const mediastatus span = io_known_span(io, &probe.position, &probe.size, false);
 if(span != media_ok) return span;
 probe.io = *io;
 probe.max_size_len = 8;
 probe.scale_ns = webm_tick_ns;
 probe.lacing = 1;
 const mediastatus status = webm_read_header(&probe, nullptr);
 if(probe.is_webm && (status == media_ok || status == invalid_media || status == no_source)) {
  *matches = true;
  return media_ok;
 }
 if(status == invalid_media || status == no_source) return media_ok;
 return status;
}
const demuxer_ops webm_demuxer_ops = {
.state_size = sizeof(WebmDemuxer),
.needs_known_size = true,
.probe = webm_probe,
.open = webm_open,
.close = webm_close,
.seek = webm_seek,
.next = webm_next,
};
