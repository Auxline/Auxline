// SPDX-License-Identifier: Apache-2.0
#include "../demux-ops.h"
#include "state.h"
#include <math.h>
#include <stddefer.h>
#include <stdlib.h>
#include <string.h>
static mediastatus webm_read_header(webmdemux *d, bool probe) {
 ebml_element header = {};
 mediastatus status = webm_element(d, d->size, &header);
 if(status != media_ok) return status;
 if(header.id != UINT32_C(0x1a45dfa3) || header.unknown) return invalid_media;
 enum { version, read_version, id_limit, size_limit, doc_version, doc_read, doc_name };
 uint64_t values[] = {1, 1, 4, 8, 1, 1};
 unsigned seen = 0;
 while(d->position < header.end) {
  ebml_element child = {};
  status = webm_child(d, header.end, &child);
  if(status != media_ok) return status;
  unsigned field;
  switch(child.id) {
  case UINT32_C(0x4286): field = version; break;
  case UINT32_C(0x42f7): field = read_version; break;
  case UINT32_C(0x42f2): field = id_limit; break;
  case UINT32_C(0x42f3): field = size_limit; break;
  case UINT32_C(0x4287): field = doc_version; break;
  case UINT32_C(0x4285): field = doc_read; break;
  case UINT32_C(0x4282): field = doc_name; break;
  default: field = UINT_MAX; break;
  }
  if(field != UINT_MAX) {
   seen |= 1U << field;
   if(field == doc_name) {
    uint8_t name[9];
    size_t count = (size_t)(child.end - child.data);
    if(!count) return invalid_media;
    if(count > sizeof(name)) count = sizeof(name);
    status = webm_cursor_read(d, name, count, child.end);
    if(status != media_ok) return status;
    const uint8_t *end = memchr(name, 0, count);
    const size_t length = end ? (size_t)(end - name) : count;
    if(length != 4 || memcmp(name, "webm", 4)) return no_source;
    if(probe) return media_ok;
   } else {
    status = webm_int_default(d, &child, &values[field]);
    if(status != media_ok) return status;
   }
  }
  status = webm_cursor_seek(d, child.end);
  if(status != media_ok) return status;
 }
 if(!(seen & (1U << doc_name)) || values[read_version] != 1 || values[id_limit] != 4 || !values[size_limit] || values[size_limit] > 8) return invalid_media;
 if(values[doc_read] > 4) return no_source;
 d->max_size_len = (unsigned)values[size_limit];
 return media_ok;
}
mediastatus webm_ns_to_samples(uint64_t nanoseconds, uint64_t *samples) {
 *samples = 0;
 if(nanoseconds > UINT64_C(1'000'000'000)) return no_source;
 *samples = (nanoseconds * pcm_rate + 500'000'000) / 1'000'000'000;
 return media_ok;
}
static uint64_t webm_clamp_u64(const long double value) {
 if(!isfinite(value) || value <= 0.0L) return 0;
 if(value >= (long double)UINT64_MAX) return UINT64_MAX;
 return (uint64_t)value;
}
static mediastatus webm_seek(void *state, uint64_t sample) {
 webmdemux *demuxer = state;
 mediastatus status = media_ok;
 if(!sample && demuxer->start_pos) return media_ok;
 const bool past_seen = sample > demuxer->seen_through;
 demuxer->start_pos = 0;
 webm_clear_pending(demuxer);
 demuxer->pending_anchor = UINT64_MAX;
 demuxer->last_pts_ns = INT64_MIN;
 demuxer->cluster_end = 0;
 demuxer->has_cluster_ts = 0;
 demuxer->cluster_unknown = 0;
 if(!sample) return webm_cursor_seek(demuxer, demuxer->first_cluster);
 const uint64_t before = sample > demuxer->preroll ? sample - demuxer->preroll : 0;
 const long double out_target_samples = (long double)before + (long double)demuxer->origin_sample;
 const long double seen_target_samples = out_target_samples + (demuxer->codec_delay_ns != 0 ? 0.0L : (long double)demuxer->delay);
 const long double seen_target_ns = seen_target_samples * 1000000000.0L / 48000.0L;
 const uint64_t target_ns = webm_clamp_u64(seen_target_ns);
 if(!demuxer->cues_loaded && past_seen) {
  status = webm_load_cues(demuxer);
  if(status != media_ok) return status;
 }
 observed_cue selected = {};
 bool has_selected = false;
 observed_cue known = {};
 const bool has_known = cue_anchor(demuxer->observed.entries, demuxer->observed.size, target_ns, &known);
 if(demuxer->cues_use_pts) {
  has_selected = cue_anchor(demuxer->cues, demuxer->cue_count, target_ns, &selected);
 } else if(demuxer->cue_count) {
  const uint64_t idx_preroll = has_known && demuxer->preroll < 12000 ? 12000 : demuxer->preroll;
  const uint64_t indexed_before = sample > idx_preroll ? sample - idx_preroll : 0;
  const long double idx_target_ns = seen_target_ns - (long double)(before - indexed_before) * 1000000000.0L / 48000.0L;
  status = webm_valid_cue(demuxer, webm_clamp_u64(idx_target_ns + (long double)demuxer->codec_delay_ns), webm_clamp_u64(idx_target_ns),
                          has_known && !past_seen ? known.position : 0, &selected, &has_selected);
  if(status != media_ok) return status;
 }
 if(has_known && (!has_selected || known.time_ns > selected.time_ns || (known.time_ns == selected.time_ns && known.position < selected.position))) {
  selected = known;
  has_selected = true;
 }
 return webm_cursor_seek(demuxer, has_selected ? selected.position : demuxer->first_cluster);
}
static mediastatus webm_open(const demux_source *source, void *state, mediainfo *info) {
 webmdemux *demuxer = state;
 demuxer->io = source->io;
 demuxer->position = source->origin;
 demuxer->size = source->size;
 demuxer->scale_ns = webm_tick_ns;
 demuxer->preroll = 3840;
 demuxer->max_size_len = 8;
 demuxer->last_pts_ns = INT64_MIN;
 mediastatus status = webm_read_header(demuxer, false);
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
 webm_tracks tracks = {};
 defer free(tracks.numbers);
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
  case UINT32_C(0x1654ae6b): status = webm_parse_tracks(demuxer, &entry, &tracks, info); break;
  case UINT32_C(0x114d9b74): status = webm_parse_seekhead(demuxer, &entry); break;
  case webm_cues_id: demuxer->cues_offset = entry.header; break;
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
  if(demuxer->duration_ticks > 0.0 && milliseconds > 0.0L && milliseconds <= 8640000000.0L) info->duration_ms = (int64_t)llroundl(milliseconds);
 }
 demuxer->start_pos = 1;
 return media_ok;
}
static void webm_close(void *state) {
 webmdemux *demuxer = state;
 webm_clear_pending(demuxer);
 free(demuxer->block);
 free(demuxer->cues);
 free(demuxer->observed.entries);
}
static mediastatus webm_probe(const demux_source *source, bool *matches) {
 webmdemux probe = {.io = source->io, .position = source->origin, .size = source->size, .max_size_len = 8};
 const mediastatus status = webm_read_header(&probe, true);
 *matches = status == media_ok;
 return status == invalid_media || status == no_source ? media_ok : status;
}
const demuxer_ops webm_demuxer_ops = {
.state_size = sizeof(webmdemux),
.needs_known_size = true,
.probe = webm_probe,
.open = webm_open,
.close = webm_close,
.seek = webm_seek,
.next = webm_next,
};
