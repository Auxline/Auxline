// SPDX-License-Identifier: Apache-2.0
#include "track.h"
bool deck_track_view(const plr *snapshot, trackref *view) {
 if(!snapshot || !snapshot->has_track || !track_range_ok(&snapshot->track)) return false;
 if(snapshot->track.audio_track_count && !snapshot->track.audio_tracks) return false;
 *view = snapshot->track;
 view->position_ms = snapshot->position_ms;
 if(snapshot->source_range.present) {
  if((view->has_source_range && (snapshot->source_range.start_ms != view->source_start_ms || snapshot->source_range.end_ms != view->source_end_ms)) ||
     snapshot->source_range.start_ms < 0 || snapshot->source_range.end_ms <= snapshot->source_range.start_ms)
   return false;
  view->has_source_range = true;
  view->source_start_ms = snapshot->source_range.start_ms;
  view->source_end_ms = snapshot->source_range.end_ms;
 }
 if(view->has_source_range && view->position_ms < view->source_start_ms) view->position_ms = view->source_start_ms;
 return true;
}
bool deck_track_range(trackref *track, const ref_view *reference, trackrange snapshot_range, trackrange *resolved_range) {
 const bool ref_has_start = (reference->flags & 0x80) != 0;
 const bool reference_has_end = (reference->flags & 0x100) != 0;
 if(ref_has_start != reference_has_end) return false;
 if(snapshot_range.present && (snapshot_range.start_ms < 0 || snapshot_range.end_ms <= snapshot_range.start_ms)) return false;
 const trackrange ranges[] = {
 {ref_has_start, reference->src_start_ms, reference->src_end_ms},
 {track->has_source_range, track->source_start_ms, track->source_end_ms},
 };
 trackrange selected = snapshot_range.present ? snapshot_range : (trackrange){};
 for(size_t i = 0; i < _Countof(ranges); ++i) {
  if(!ranges[i].present) continue;
  if(selected.present && !range_equal(selected, ranges[i])) return false;
  selected = ranges[i];
 }
 track->has_source_range = selected.present;
 track->source_start_ms = selected.start_ms;
 track->source_end_ms = selected.end_ms;
 *resolved_range = selected;
 return true;
}
