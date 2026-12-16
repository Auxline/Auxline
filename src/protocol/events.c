// SPDX-License-Identifier: Apache-2.0
#include "response-writer.h"
#include <stddefer.h>
#include <stdlib.h>
bool response_ready(strview session_id, bool resumed, jsonreply *out) {
 jsonreply b = {};
 bool ok = lit(&b, "{\"op\":\"ready\",\"resumed\":") && boolean(&b, resumed) && lit(&b, ",\"sessionId\":") && string(&b, session_id) && byte(&b, '}');
 return finish(out, &b, ok);
}
static bool track_event_prefix(jsonreply *buffer, const char *type, strview guild_id, uint64_t instance, strview encoded_track, int64_t position_ms, strview user_data_json) {
 if(position_ms < 0) return false;
 DecodedTrack *decoded = nullptr;
 if(track_decode(encoded_track, &decoded) != codec_ok) return false;
 defer free(decoded);
 trackref event_track = *decoded_view(decoded);
 event_track.position_ms = position_ms;
 return event_prefix(buffer, type, guild_id) && lit(buffer, ",\"instance\":") && unsigned_number(buffer, instance) && lit(buffer, ",\"track\":") &&
        append_encoded(buffer, &event_track, false, user_data_json);
}
bool track_start_event(strview guild_id, uint64_t instance, strview encoded_track, int64_t position_ms, strview user_data_json, jsonreply *out) {
 jsonreply buffer = {};
 const bool ok = track_event_prefix(&buffer, "TrackStartEvent", guild_id, instance, encoded_track, position_ms, user_data_json) && byte(&buffer, '}');
 return finish(out, &buffer, ok);
}
bool reply_track_end(strview guild_id, uint64_t instance, strview encoded_track, strview reason, int64_t position_ms, strview user_data_json, jsonreply *out) {
 jsonreply buffer = {};
 const bool ok = track_event_prefix(&buffer, "TrackEndEvent", guild_id, instance, encoded_track, position_ms, user_data_json) && lit(&buffer, ",\"reason\":") &&
                 string(&buffer, reason) && byte(&buffer, '}');
 return finish(out, &buffer, ok);
}
bool track_error_event(strview guild_id, uint64_t instance, strview encoded_track, int64_t position_ms, strview message, strview severity, strview cause, strview user_data_json,
                       jsonreply *out) {
 jsonreply buffer = {};
 const bool ok = track_event_prefix(&buffer, "TrackExceptionEvent", guild_id, instance, encoded_track, position_ms, user_data_json) &&
                 lit(&buffer, ",\"exception\":{\"message\":") && string(&buffer, message) && lit(&buffer, ",\"severity\":") && string(&buffer, severity) &&
                 lit(&buffer, ",\"cause\":") && string(&buffer, cause) && byte(&buffer, '}') && byte(&buffer, '}');
 return finish(out, &buffer, ok);
}
bool track_stuck_event(strview guild_id, uint64_t instance, strview encoded_track, int64_t position_ms, uint64_t threshold_ms, strview user_data_json, jsonreply *out) {
 jsonreply buffer = {};
 const bool ok = track_event_prefix(&buffer, "TrackStuckEvent", guild_id, instance, encoded_track, position_ms, user_data_json) && lit(&buffer, ",\"thresholdMs\":") &&
                 unsigned_number(&buffer, threshold_ms) && byte(&buffer, '}');
 return finish(out, &buffer, ok);
}
bool reply_player_update(const plrupdate *update, int64_t time_ms, jsonreply *out) {
 jsonreply b = {};
 bool ok = update && lit(&b, "{\"op\":\"playerUpdate\",\"guildId\":") && string(&b, update->guild_id) && lit(&b, ",\"state\":") &&
           append_state(&b, update->voice_status, update->position_ms, time_ms);
 if(ok && update->sent_at_ms > 0) {
  b.size -= 1;
  ok = lit(&b, ",\"sentAt\":") && signed_number(&b, update->sent_at_ms) && lit(&b, ",\"rate\":") && real_number(&b, update->rate) && byte(&b, '}');
 }
 ok = ok && byte(&b, '}');
 return finish(out, &b, ok);
}
static bool append_level_value(jsonreply *buffer, float value) {
 if(!isfinite(value) || value < 0.0f) value = 0.0f;
 else if(value > 1.0f) value = 1.0f;
 return real_number(buffer, (double)(roundf(value * 1000.0F) / 1000.0F));
}
static bool append_levels(jsonreply *buffer, const float *values, size_t count) {
 if(!byte(buffer, '[')) return false;
 for(size_t index = 0; index < count; ++index)
  if((index != 0 && !byte(buffer, ',')) || !append_level_value(buffer, values[index])) return false;
 return byte(buffer, ']');
}
static bool level_pair(jsonreply *buffer, const float values[2]) {
 return lit(buffer, "{\"left\":") && append_level_value(buffer, values[0]) && lit(buffer, ",\"right\":") && append_level_value(buffer, values[1]) && byte(buffer, '}');
}
bool reply_levels(const metersnap *snapshot, strview guild_id, int64_t position_ms, jsonreply *out) {
 jsonreply buffer = {};
 const bool ok = discord_id_valid(guild_id) && position_ms >= 0 && event_prefix(&buffer, "AudioLevelsEvent", guild_id) && lit(&buffer, ",\"position\":") &&
                 signed_number(&buffer, position_ms) && lit(&buffer, ",\"rms\":") && level_pair(&buffer, snapshot->rms) && lit(&buffer, ",\"peak\":") &&
                 level_pair(&buffer, snapshot->sample_peak) && lit(&buffer, ",\"envelope\":{\"left\":") && append_levels(&buffer, snapshot->envelope[0], envelope_bins) &&
                 lit(&buffer, ",\"right\":") && append_levels(&buffer, snapshot->envelope[1], envelope_bins) &&
                 lit(&buffer, "},\"bands\":{\"hz\":[125,250,500,1000,2000,4000,8000,12000],\"left\":") && append_levels(&buffer, snapshot->freq_probes[0], meter_bands) &&
                 lit(&buffer, ",\"right\":") && append_levels(&buffer, snapshot->freq_probes[1], meter_bands) && lit(&buffer, "}}");
 return finish(out, &buffer, ok);
}
