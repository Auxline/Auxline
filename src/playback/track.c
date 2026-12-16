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
bool deck_track_range(trackref *track, trackrange snapshot_range, trackrange *resolved_range) {
 if(snapshot_range.present && (snapshot_range.start_ms < 0 || snapshot_range.end_ms <= snapshot_range.start_ms)) return false;
 const trackrange encoded = {track->has_source_range, track->source_start_ms, track->source_end_ms};
 if(encoded.present && snapshot_range.present && !range_equal(encoded, snapshot_range)) return false;
 const trackrange selected = encoded.present ? encoded : snapshot_range.present ? snapshot_range : (trackrange){};
 track->has_source_range = selected.present;
 track->source_start_ms = selected.start_ms;
 track->source_end_ms = selected.end_ms;
 *resolved_range = selected;
 return true;
}
