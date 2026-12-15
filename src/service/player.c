// SPDX-License-Identifier: Apache-2.0
#include "player.h"
#include "json-check.h"
#include "../protocol/filters.h"
#include "../media/fetch/labels.h"
#include "../protocol/responses.h"
#include "../voice/gateway/endpoint.h"
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
struct ParsedPatch {
 yyjson_doc *document;
 uint16_t filter_requests;
 plrpatch patch;
 voicestate voice;
 DecodedTrack *decoded_track;
 bool has_wanted_id;
};
static bool printable_string(const yyjson_val *value, size_t maximum, strview *out) {
 if(!yyjson_is_str(value)) return false;
 const char *data = yyjson_get_str(value);
 const size_t size = yyjson_get_len(value);
 if(!data || !size || size > maximum) return false;
 for(size_t index = 0; index < size; ++index) {
  const unsigned char character = (unsigned char)data[index];
  if(character <= 32 || character >= 127) return false;
 }
 *out = (strview){data, size};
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
 gateway_endpoint endpoint;
 if(!printable_string(yyjson_obj_get(voice, "token"), 4096, &state->token) || !printable_string(yyjson_obj_get(voice, "sessionId"), 512, &state->session_id) ||
    !printable_string(yyjson_obj_get(voice, "endpoint"), 512, &state->endpoint) || !printable_string(yyjson_obj_get(voice, "channelId"), 20, &state->channel_id) ||
    !endpoint_parse(state->endpoint.data, state->endpoint.size, &endpoint) || !discord_id_valid(state->channel_id))
  return false;
 owned_patch->patch.voice = &owned_patch->voice;
 return true;
}
static bool parse_track(ParsedPatch *owned, const yyjson_val *root, patchstatus *status) {
 plrpatch *patch = &owned->patch;
 const yyjson_val *track = yyjson_obj_get(root, "track");
 const yyjson_val *encoded = nullptr;
 const yyjson_val *identifier = nullptr;
 if(track) {
  if(yyjson_is_null(track)) {
   patch->set_track = true;
   return true;
  }
  if(!yyjson_is_obj(track)) return false;
  yyjson_obj_iter iter = yyjson_obj_iter_with((yyjson_val *)track);
  yyjson_val *key;
  while((key = yyjson_obj_iter_next(&iter))) {
   if(yyjson_equals_str(key, "encoded") || yyjson_equals_str(key, "identifier") || yyjson_equals_str(key, "userData") || yyjson_equals_str(key, "audioTrackId")) continue;
   *status = patch_unknown;
   return false;
  }
  encoded = yyjson_obj_get(track, "encoded");
  identifier = yyjson_obj_get(track, "identifier");
  if(encoded && identifier) return false;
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
   if(size > 4096) return false;
  }
  const yyjson_val *rendition = yyjson_obj_get(track, "audioTrackId");
  if(rendition && (!printable_string(rendition, 256, &patch->wanted_rendition) || (!encoded && !identifier))) return false;
  if(!encoded && !identifier && !patch->user_data_json.size) return false;
 }
 if(identifier) {
  if(!yyjson_is_str(identifier) || !label_valid((strview){yyjson_get_str(identifier), yyjson_get_len(identifier)}, 2048)) return false;
  owned->has_wanted_id = true;
 }
 if(encoded) {
  patch->set_track = true;
  if(!yyjson_is_null(encoded)) {
   if(!printable_string(encoded, encoded_limit, &patch->encoded_track)) return false;
   const codecrc result = track_decode(patch->encoded_track, &owned->decoded_track);
   if(result != codec_ok) {
    if(result == codec_nomem || result == codec_error) *status = patch_nomem;
    return false;
   }
   patch->track = decoded_view(owned->decoded_track);
  }
 }
 if(patch->wanted_rendition.size && !owned->has_wanted_id && !patch->track) return false;
 return true;
}
static bool parse_root(ParsedPatch *owned_patch, const yyjson_val *root, patchstatus *status) {
 yyjson_obj_iter iterator = yyjson_obj_iter_with((yyjson_val *)root);
 yyjson_val *key;
 while((key = yyjson_obj_iter_next(&iterator))) {
  if(yyjson_equals_str(key, "filters") || yyjson_equals_str(key, "voice") || yyjson_equals_str(key, "volume") || yyjson_equals_str(key, "bitrate") ||
     yyjson_equals_str(key, "filterRamp") || yyjson_equals_str(key, "seekRamp") || yyjson_equals_str(key, "pauseRamp") || yyjson_equals_str(key, "nextTrack") ||
     yyjson_equals_str(key, "paused") || yyjson_equals_str(key, "position") || yyjson_equals_str(key, "endTime") || yyjson_equals_str(key, "audioLevels") ||
     yyjson_equals_str(key, "track"))
   continue;
  *status = patch_unknown;
  return false;
 }
 static const struct {
  const char *key;
  unsigned min, max;
  size_t value, set;
 } numbers[] = {
 {"volume", 0, 1000, offsetof(plrpatch, volume), offsetof(plrpatch, set_volume)},
 {"bitrate", 32000, 256'000, offsetof(plrpatch, bitrate), offsetof(plrpatch, set_bitrate)},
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
   if(!yyjson_is_obj(next_track) || !printable_string(yyjson_obj_get(next_track, "encoded"), encoded_limit, &owned_patch->patch.next_encoded)) return false;
   DecodedTrack *decoded = nullptr;
   const codecrc result = track_decode(owned_patch->patch.next_encoded, &decoded);
   free(decoded);
   if(result != codec_ok) {
    if(result == codec_nomem || result == codec_error) *status = patch_nomem;
    return false;
   }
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
 if((position && !parse_uint_max(position, INT64_C(8'640'000'000), &start_ms)) ||
    (end && !yyjson_is_null(end) && (!parse_uint_max(end, INT64_C(8'640'000'000), &end_ms) || !end_ms)))
  return false;
 value->set_position = position != nullptr;
 value->position_ms = (int64_t)start_ms;
 value->set_end_time = end != nullptr;
 value->end_time_ms = (int64_t)end_ms;
 return parse_track(owned_patch, root, status);
}
ParsedPatch *patch_parse(const char *data, size_t size, patchstatus *status, bool compat) {
 *status = patch_invalid;
 if(!size || size > 1024UL * 1024UL || memchr(data, 0, size)) return nullptr;
 yyjson_doc *document = yyjson_read_opts((char *)data, size, YYJSON_READ_ALLOW_BOM, nullptr, nullptr);
 if(!document) return nullptr;
 const yyjson_val *root = yyjson_doc_get_root(document);
 if(!yyjson_is_obj(root) || !json_unique(root, 32)) {
  yyjson_doc_free(document);
  return nullptr;
 }
 filter_patch filters;
 const filters_status parsed = filters_parse(root, &filters, compat);
 const yyjson_val *voice = yyjson_obj_get(root, "voice");
 yyjson_val *token = yyjson_obj_get(voice, "token"), *voice_session = yyjson_obj_get(voice, "sessionId");
 if(parsed != filters_ok || ((filters.values.present & (1U << vib_filter)) && filters.values.vibrato.depth <= 0.0f) ||
    ((filters.values.present & (1U << trem_filter)) && filters.values.tremolo.depth <= 0.0f) ||
    (voice && !yyjson_is_null(voice) && (!yyjson_is_str(token) || !yyjson_get_len(token) || !yyjson_is_str(voice_session) || !yyjson_get_len(voice_session)))) {
  if(parsed == filters_unsupported) *status = patch_unknown;
  yyjson_doc_free(document);
  return nullptr;
 }
 ParsedPatch *owned_patch = calloc(1, sizeof(*owned_patch));
 if(!owned_patch) {
  yyjson_doc_free(document);
  *status = patch_nomem;
  return nullptr;
 }
 owned_patch->document = document;
 owned_patch->patch.set_filters = filters.present;
 owned_patch->patch.filters = filters.values;
 owned_patch->filter_requests = filters.requested;
 if(!parse_root(owned_patch, root, status) || !parse_voice(owned_patch, root)) {
  patch_free(owned_patch);
  return nullptr;
 }
 *status = patch_ok;
 return owned_patch;
}
plrpatch *patch_value(ParsedPatch *patch) { return &patch->patch; }
bool track_requested(const ParsedPatch *patch) { return patch->patch.set_track || patch->has_wanted_id; }
bool filters_enabled(const ParsedPatch *patch, uint16_t allowed) { return (patch->filter_requests & allowed) == patch->filter_requests; }
bool id_requested(const ParsedPatch *patch) { return patch->has_wanted_id; }
void keep_track(ParsedPatch *patch) {
 patch->patch.set_track = false;
 patch->patch.track = nullptr;
 patch->patch.encoded_track = (strview){};
 patch->patch.wanted_rendition = (strview){};
 free((void *)patch->patch.user_data_json.data);
 patch->patch.user_data_json = (strview){};
 patch->patch.set_paused = false;
 patch->patch.set_position = false;
 patch->patch.set_end_time = false;
 patch->has_wanted_id = false;
}
void patch_free(ParsedPatch *patch) {
 if(!patch) return;
 free(patch->decoded_track);
 free((void *)patch->patch.user_data_json.data);
 yyjson_doc_free(patch->document);
 free(patch);
}
