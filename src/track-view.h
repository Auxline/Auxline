// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
#include <stdint.h>
typedef struct trackopt {
 strview id;
 strview name;
 bool has_default;
 bool is_default;
 bool has_auto_dubbed;
 bool is_auto_dubbed;
} trackopt;
typedef struct trackref {
 strview title;
 strview author;
 strview identifier;
 strview source_name;
 strview uri;
 strview artwork_url;
 strview isrc;
 int64_t length_ms;
 int64_t position_ms;
 int64_t source_start_ms;
 int64_t source_end_ms;
 bool stream;
 bool seekable;
 bool duration_verified;
 bool has_artwork_url;
 bool has_isrc;
 bool has_source_range;
 const trackopt *audio_tracks;
 size_t audio_track_count;
} trackref;
static inline bool track_in_range(const trackref *track, int64_t position_ms) {
 return !track->has_source_range || (position_ms >= track->source_start_ms && position_ms < track->source_end_ms);
}
static inline bool track_bounds(const trackref *track) {
 if(!track->has_source_range) return true;
 const int64_t start = track->source_start_ms, end = track->source_end_ms;
 return start >= 0 && end > start && !track->stream && track->seekable && end <= track->length_ms && track->position_ms >= start && track->position_ms <= end;
}
