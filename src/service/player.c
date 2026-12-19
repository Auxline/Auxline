// SPDX-License-Identifier: Apache-2.0
#include "player.h"
#include <stddefer.h>
#include "../protocol/filters.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
struct ParsedPatch {
 yyjson_doc *document;
 uint16_t filter_requests;
 plrpatch patch;
 voicestate voice;
 DecodedTrack *decoded_track;
};
static bool nonempty_string(const yyjson_val *value, strview *out) {
 if(!yyjson_is_str(value)) return false;
 const size_t size = yyjson_get_len(value);
 if(!size) return false;
 *out = (strview){yyjson_get_str(value), size};
 return true;
}
static bool parse_uint_max(const yyjson_val *value, uint64_t maximum, uint64_t *out) {
 if(!yyjson_is_uint(value)) return false;
 const uint64_t number = yyjson_get_uint(value);
 if(number > maximum) return false;
 *out = number;
 return true;
}
static bool parse_voice(ParsedPatch *owned_patch, const yyjson_val *root) {
 const yyjson_val *voice = yyjson_obj_get(root, "voice");
 if(!voice) return true;
 owned_patch->patch.set_voice = true;
 if(yyjson_is_null(voice)) return true;
 voicestate *state = &owned_patch->voice;
 if(!nonempty_string(yyjson_obj_get(voice, "token"), &state->token) || !nonempty_string(yyjson_obj_get(voice, "sessionId"), &state->session_id) ||
    !nonempty_string(yyjson_obj_get(voice, "endpoint"), &state->endpoint) || !nonempty_string(yyjson_obj_get(voice, "channelId"), &state->channel_id))
  return false;
 owned_patch->patch.voice = &owned_patch->voice;
 return true;
}
static bool parse_encoded(const yyjson_val *value, strview *encoded, DecodedTrack **decoded, patchstatus *status) {
 if(!yyjson_is_str(value)) return false;
 *encoded = (strview){yyjson_get_str(value), yyjson_get_len(value)};
 const codecrc result = track_decode(*encoded, decoded);
 if(result == codec_nomem) *status = patch_nomem;
 return result == codec_ok;
}
static bool parse_track(ParsedPatch *owned, const yyjson_val *root, patchstatus *status) {
 plrpatch *patch = &owned->patch;
 const yyjson_val *track = yyjson_obj_get(root, "track");
 if(!track) return true;
 if(yyjson_is_null(track)) {
  patch->set_track = true;
  return true;
 }
 if(!yyjson_is_obj(track)) return false;
 const yyjson_val *encoded = yyjson_obj_get(track, "encoded");
 const yyjson_val *user_data = yyjson_obj_get(track, "userData");
 if(user_data) {
  if(!yyjson_is_obj(user_data)) return false;
  size_t size;
  char *serialized = yyjson_val_write(user_data, 0, &size);
  if(!serialized) {
   *status = patch_nomem;
   return false;
  }
  patch->user_data_json = (strview){serialized, size};
 }
 const yyjson_val *rendition = yyjson_obj_get(track, "audioTrackId");
 if(rendition && !nonempty_string(rendition, &patch->wanted_rendition)) return false;
 if(!encoded) return user_data && !rendition;
 patch->set_track = true;
 if(yyjson_is_null(encoded)) return !rendition;
 if(!parse_encoded(encoded, &patch->encoded_track, &owned->decoded_track, status)) return false;
 patch->track = decoded_view(owned->decoded_track);
 return true;
}
static bool parse_root(ParsedPatch *owned_patch, const yyjson_val *root, patchstatus *status) {
 static const struct {
  const char *key;
  unsigned min, max;
  size_t value, set;
 } numbers[] = {
 {"volume", 0, 1000, offsetof(plrpatch, volume), offsetof(plrpatch, set_volume)},
 {"bitrate", opus_min_bps, opus_max_bps, offsetof(plrpatch, bitrate), offsetof(plrpatch, set_bitrate)},
 {"filterRamp", 0, 1000, offsetof(plrpatch, filter_ramp), offsetof(plrpatch, set_filter_ramp)},
 {"seekRamp", 0, 1000, offsetof(plrpatch, seek_ramp), offsetof(plrpatch, set_seek_ramp)},
 {"pauseRamp", 0, 1000, offsetof(plrpatch, pause_ramp), offsetof(plrpatch, set_pause_ramp)},
 };
 char *patch = (char *)&owned_patch->patch;
 for(size_t i = 0; i < _Countof(numbers); ++i) {
  const yyjson_val *value = yyjson_obj_get(root, numbers[i].key);
  if(!value) continue;
  uint64_t number;
  if(!parse_uint_max(value, numbers[i].max, &number) || number < numbers[i].min) return false;
  *(int *)(patch + numbers[i].value) = (int)number;
  *(bool *)(patch + numbers[i].set) = true;
 }
 const yyjson_val *next_track = yyjson_obj_get(root, "nextTrack");
 if(next_track) {
  owned_patch->patch.set_next_track = true;
  if(!yyjson_is_null(next_track)) {
   DecodedTrack *decoded;
   if(!yyjson_is_obj(next_track) || !parse_encoded(yyjson_obj_get(next_track, "encoded"), &owned_patch->patch.next_encoded, &decoded, status)) return false;
   free(decoded);
  }
 }
 plrpatch *value = &owned_patch->patch;
 const yyjson_val *paused = yyjson_obj_get(root, "paused");
 const yyjson_val *levels = yyjson_obj_get(root, "audioLevels");
 if((paused && !yyjson_is_bool(paused)) || (levels && !yyjson_is_bool(levels))) return false;
 value->set_paused = paused != nullptr;
 value->paused = yyjson_get_bool(paused);
 value->set_audio_levels = levels != nullptr;
 value->audio_levels = yyjson_get_bool(levels);
 const yyjson_val *position = yyjson_obj_get(root, "position");
 const yyjson_val *end = yyjson_obj_get(root, "endTime");
 uint64_t start_ms = 0, end_ms = 0;
 if((position && !parse_uint_max(position, INT64_MAX, &start_ms)) || (end && !yyjson_is_null(end) && (!parse_uint_max(end, INT64_MAX, &end_ms) || !end_ms))) return false;
 value->set_position = position != nullptr;
 value->position_ms = (int64_t)start_ms;
 value->set_end_time = end != nullptr;
 value->end_time_ms = (int64_t)end_ms;
 return parse_track(owned_patch, root, status);
}
ParsedPatch *patch_parse(const char *data, size_t size, patchstatus *status, bool compat) {
 *status = patch_invalid;
 yyjson_doc *document = yyjson_read(data, size, YYJSON_READ_ALLOW_BOM);
 if(!document) return nullptr;
 defer yyjson_doc_free(document);
 const yyjson_val *root = yyjson_doc_get_root(document);
 filter_patch filters;
 const filters_status parsed = filters_parse(root, &filters, compat);
 if(parsed != filters_ok) return nullptr;
 ParsedPatch *owned_patch = calloc(1, sizeof(*owned_patch));
 if(!owned_patch) {
  *status = patch_nomem;
  return nullptr;
 }
 owned_patch->document = document;
 document = nullptr;
 owned_patch->patch.set_filters = filters.present;
 owned_patch->patch.filters = filters.values;
 owned_patch->filter_requests = filters.requested;
 if(!parse_voice(owned_patch, root) || !parse_root(owned_patch, root, status)) {
  patch_free(owned_patch);
  return nullptr;
 }
 *status = patch_ok;
 return owned_patch;
}
plrpatch *patch_value(ParsedPatch *patch) { return &patch->patch; }
bool track_requested(const ParsedPatch *patch) { return patch->patch.set_track; }
bool filters_enabled(const ParsedPatch *patch, uint16_t allowed) { return (patch->filter_requests & allowed) == patch->filter_requests; }
void keep_track(ParsedPatch *patch) {
 patch->patch.set_track = false;
 patch->patch.track = nullptr;
 patch->patch.encoded_track = (strview){};
 patch->patch.wanted_rendition = (strview){};
 text_free(patch->patch.user_data_json);
 patch->patch.user_data_json = (strview){};
 patch->patch.set_paused = false;
 patch->patch.set_position = false;
 patch->patch.set_end_time = false;
}
void patch_free(ParsedPatch *patch) {
 if(!patch) return;
 free(patch->decoded_track);
 text_free(patch->patch.user_data_json);
 yyjson_doc_free(patch->document);
 free(patch);
}
