// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "response-writer.h"
#include <stdlib.h>
void json_reply_free(jsonreply *response) {
 free(response->data);
 *response = (jsonreply){};
}
static bool optional_string(jsonreply *buffer, bool present, strview value) { return present ? string(buffer, value) : lit(buffer, "null"); }
static bool append_track_info(jsonreply *buffer, const trackref *track, int64_t position) {
 const bool valid = track_range_ok(track);
 const strview id = valid ? track->identifier : (strview){};
 return lit(buffer, "{\"identifier\":") && string(buffer, id) && lit(buffer, ",\"isSeekable\":") && boolean(buffer, track->seekable) && lit(buffer, ",\"author\":") &&
        string(buffer, track->author) && lit(buffer, ",\"length\":") && signed_number(buffer, track->length_ms) && lit(buffer, ",\"isStream\":") &&
        boolean(buffer, track->stream) && lit(buffer, ",\"position\":") && signed_number(buffer, position) && lit(buffer, ",\"title\":") && string(buffer, track->title) &&
        lit(buffer, ",\"uri\":") && optional_string(buffer, valid && track->uri.size, track->uri) && lit(buffer, ",\"artworkUrl\":") &&
        optional_string(buffer, track->has_artwork_url, track->artwork_url) && lit(buffer, ",\"isrc\":") && optional_string(buffer, track->has_isrc, track->isrc) &&
        lit(buffer, ",\"sourceName\":") && string(buffer, track->source_name) && byte(buffer, '}');
}
static bool valid_options(const trackref *track) {
 if(!track->audio_tracks || track->audio_track_count < 2 || track->audio_track_count > 32) return false;
 size_t defaults = 0;
 for(size_t i = 0; i < track->audio_track_count; ++i) {
  const trackopt *item = &track->audio_tracks[i];
  if(!item->id.size || item->id.size > 256 || !item->name.size || item->name.size > 128) return false;
  for(size_t j = 0; j < item->id.size; ++j)
   if((unsigned char)item->id.data[j] < 0x21 || (unsigned char)item->id.data[j] > 0x7e) return false;
  for(size_t j = 0; j < i; ++j)
   if(text_equal(item->id, track->audio_tracks[j].id)) return false;
  if(item->has_default && item->is_default && ++defaults > 1) return false;
 }
 return true;
}
static bool append_options(jsonreply *buffer, const trackref *track) {
 if(!valid_options(track)) return true;
 jsonreply options = {};
 bool ok = byte(&options, '[');
 for(size_t i = 0; ok && i < track->audio_track_count; ++i) {
  const trackopt *item = &track->audio_tracks[i];
  ok = (!i || byte(&options, ',')) && lit(&options, "{\"id\":") && string(&options, item->id) && lit(&options, ",\"name\":") && string(&options, item->name);
  if(ok && item->has_default) ok = lit(&options, ",\"isDefault\":") && boolean(&options, item->is_default);
  if(ok && item->has_auto_dubbed) ok = lit(&options, ",\"isAutoDubbed\":") && boolean(&options, item->is_auto_dubbed);
  ok = ok && byte(&options, '}');
 }
 ok = ok && byte(&options, ']');
 if(ok && options.size <= 8192) ok = lit(buffer, "\"audioTracks\":") && append(buffer, options.data, options.size);
 json_reply_free(&options);
 return ok;
}
static bool append_user_data(jsonreply *buffer, strview json) {
 if(!json.size) return lit(buffer, "{}");
 if(!json.data || json.size > 65536 || json.data[0] != '{') return false;
 return append(buffer, json.data, json.size);
}
bool json_append_track(jsonreply *buffer, const trackref *track, strview encoded, int64_t position, bool options, strview user_data) {
 return lit(buffer, "{\"encoded\":") && string(buffer, encoded) && lit(buffer, ",\"info\":") && append_track_info(buffer, track, position) && lit(buffer, ",\"pluginInfo\":{") &&
        (!options || append_options(buffer, track)) && lit(buffer, "},\"userData\":") && append_user_data(buffer, user_data) && byte(buffer, '}');
}
static bool append_voice(jsonreply *buffer, const plr *player) {
 if(!player->has_voice) return lit(buffer, "{\"channelId\":null,\"endpoint\":\"\",\"sessionId\":\"\",\"token\":\"\"}");
 return lit(buffer, "{\"channelId\":") && string(buffer, player->voice.channel_id) && lit(buffer, ",\"endpoint\":") && string(buffer, player->voice.endpoint) &&
        lit(buffer, ",\"sessionId\":") && string(buffer, player->voice.session_id) && lit(buffer, ",\"token\":") && string(buffer, player->voice.token) && byte(buffer, '}');
}
static bool append_player_track(jsonreply *buffer, const plr *player) {
 if(!player->has_track) return lit(buffer, "null");
 trackref track = player->track;
 track.position_ms = player->position_ms;
 char *encoded = nullptr;
 size_t encoded_size = 0;
 if(track_encode(&track, &encoded, &encoded_size) != codec_ok) return false;
 const bool ok = json_append_track(buffer, &track, (strview){encoded, encoded_size}, player->position_ms, true, player->user_data_json);
 free(encoded);
 return ok;
}
static bool append_player(jsonreply *buffer, const plr *player, int64_t time) {
 return player && lit(buffer, "{\"filters\":") && append_filters(buffer, player) && lit(buffer, ",\"guildId\":") && string(buffer, player->guild_id) &&
        lit(buffer, ",\"paused\":") && boolean(buffer, player->paused) && lit(buffer, ",\"audioLevels\":") && boolean(buffer, player->audio_levels) && lit(buffer, ",\"state\":") &&
        append_state(buffer, player->voice_status, player->position_ms, time) && lit(buffer, ",\"track\":") && append_player_track(buffer, player) && lit(buffer, ",\"voice\":") &&
        append_voice(buffer, player) && lit(buffer, ",\"volume\":") && signed_number(buffer, player->volume) && byte(buffer, '}');
}
static bool reply_empty_load(jsonreply *out) {
 jsonreply b = {};
 bool ok = lit(&b, "{\"loadType\":\"empty\",\"data\":null}");
 return finish(out, &b, ok);
}
static bool append_loaded(jsonreply *buffer, const trackref *track, bool options) {
 char *encoded = nullptr;
 size_t size = 0;
 if(track_encode(track, &encoded, &size) != codec_ok) return false;
 const bool ok = json_append_track(buffer, track, (strview){encoded, size}, track->position_ms, options, (strview){});
 free(encoded);
 return ok;
}
static bool append_collection(jsonreply *buffer, const collection_view *collection) {
 static const char *const kinds[] = {"playlist", "album", "artist", "mix", "radio"};
 jsonreply b = {};
 const uint32_t flags = collection->flags;
 bool ok = lit(&b, "{\"sourceName\":") && string(&b, collection->source_name) && lit(&b, ",\"loadedTracks\":") && unsigned_number(&b, collection->loaded_tracks);
 if(ok && (flags & collection_has_kind) && collection->kind < _Countof(kinds))
  ok = lit(&b, ",\"kind\":") && string(&b, (strview){kinds[collection->kind], strlen(kinds[collection->kind])});
 const struct {
  uint32_t flag;
  const char *key;
  strview value;
 } fields[] = {
 {collection_has_id, "identifier", collection->identifier}, {collection_has_uri, "uri", collection->uri}, {0, "artworkUrl", collection->artwork_url},
 {collection_has_author, "author", collection->author},     {0, "authorUrl", collection->author_url},
 };
 for(size_t i = 0; ok && i < _Countof(fields); ++i)
  if(fields[i].flag ? flags & fields[i].flag : fields[i].value.size != 0)
   ok = byte(&b, ',') && string(&b, (strview){fields[i].key, strlen(fields[i].key)}) && byte(&b, ':') && string(&b, fields[i].value);
 if(ok && (flags & collection_total)) ok = lit(&b, ",\"totalTracks\":") && unsigned_number(&b, collection->total_tracks);
 if(ok && (flags & 0x80)) ok = lit(&b, ",\"partial\":") && boolean(&b, (flags & 0x00000100U) != 0);
 if(ok && (flags & collection_duration)) ok = lit(&b, ",\"loadedDurationMs\":") && unsigned_number(&b, collection->known_dur_ms);
 if(ok && (flags & 0x400)) ok = lit(&b, ",\"totalDurationMs\":") && unsigned_number(&b, collection->total_duration_ms);
 ok = ok && byte(&b, '}');
 if(ok && b.size <= 8192) ok = lit(buffer, "\"collection\":") && append(buffer, b.data, b.size);
 json_reply_free(&b);
 return ok;
}
bool reply_load_failure(media_error_code code, jsonreply *out) {
 if(code == error_no_matches || code == error_no_source) return reply_empty_load(out);
 const char *message = "audio source resolution failed";
 if(code == error_network || code == error_timeout) message = "audio source request failed";
 else if(code == access_err) message = "audio source access denied";
 else if(code == bad_media_err) message = "invalid source metadata";
 jsonreply b = {};
 const bool ok = lit(&b, "{\"loadType\":\"error\",\"data\":{\"message\":") && string(&b, (strview){message, strlen(message)}) &&
                 lit(&b, ",\"severity\":\"fault\",\"cause\":\"source resolution failed\",\"causeStackTrace\":\"\"}}");
 return finish(out, &b, ok);
}
bool response_load(const load_result_view *load, jsonreply *out) {
 if((load->track_count && !load->tracks) || (load->type == load_empty && load->track_count) || (load->type == load_track && load->track_count != 1))
  return reply_load_failure(bad_media_err, out);
 if(!load->track_count) return reply_empty_load(out);
 jsonreply b = {};
 bool ok = false;
 if(load->type == load_track) {
  ok = lit(&b, "{\"loadType\":\"track\",\"data\":") && append_loaded(&b, load->tracks, true) && byte(&b, '}');
 } else if(load->type == load_search || load->type == load_playlist) {
  const bool playlist = load->type == load_playlist;
  if(playlist) {
   ok = load->selected_track >= -1 && (load->selected_track < 0 || (size_t)load->selected_track < load->track_count) &&
        lit(&b, "{\"loadType\":\"playlist\",\"data\":{\"info\":{\"selectedTrack\":") && signed_number(&b, load->selected_track) && lit(&b, ",\"name\":") &&
        string(&b, load->playlist_name) && lit(&b, "},\"pluginInfo\":{") && (!(load->flags & 0x1) || append_collection(&b, &load->collection)) && lit(&b, "},\"tracks\":[");
  } else {
   ok = lit(&b, "{\"loadType\":\"search\",\"data\":[");
  }
  for(size_t i = 0; ok && i < load->track_count; ++i) ok = (!i || byte(&b, ',')) && append_loaded(&b, &load->tracks[i], false);
  ok = ok && byte(&b, ']') && (!playlist || byte(&b, '}')) && byte(&b, '}');
 }
 if(!ok) {
  json_reply_free(&b);
  return reply_load_failure(bad_media_err, out);
 }
 return finish(out, &b, true);
}
bool response_track(const trackref *track, strview encoded, jsonreply *out) {
 jsonreply b = {};
 const bool ok = json_append_track(&b, track, encoded, track->position_ms, false, (strview){});
 return finish(out, &b, ok);
}
bool reply_player(const plr *player, int64_t time_ms, jsonreply *out) {
 jsonreply b = {};
 bool ok = append_player(&b, player, time_ms);
 return finish(out, &b, ok);
}
bool reply_players(plr *const *players, size_t count, int64_t time_ms, jsonreply *out) {
 jsonreply b = {};
 bool ok = count <= session_players && (players || !count) && byte(&b, '[');
 for(size_t i = 0; ok && i < count; ++i) ok = (!i || byte(&b, ',')) && append_player(&b, players[i], time_ms);
 ok = ok && byte(&b, ']');
 return finish(out, &b, ok);
}
bool reply_session(sess_settings settings, jsonreply *out) {
 jsonreply b = {};
 bool ok = lit(&b, "{\"resuming\":") && boolean(&b, settings.resuming) && lit(&b, ",\"timeout\":") && signed_number(&b, settings.timeout_seconds) && byte(&b, '}');
 return finish(out, &b, ok);
}
bool response_stats(const statssnap *s, bool v1, bool event, jsonreply *out) {
 jsonreply b = {};
 bool ok = s && byte(&b, '{') && (!event || lit(&b, "\"op\":\"stats\",")) && lit(&b, "\"players\":") && signed_number(&b, s->players) && lit(&b, ",\"playingPlayers\":") &&
           signed_number(&b, s->playing_players) && lit(&b, ",\"uptime\":") && unsigned_number(&b, s->uptime_ms) && lit(&b, ",\"memory\":{\"free\":") &&
           unsigned_number(&b, s->memory.free_bytes) && lit(&b, ",\"used\":") && unsigned_number(&b, s->memory.used_bytes) && lit(&b, ",\"allocated\":") &&
           unsigned_number(&b, s->memory.allocated_bytes) && lit(&b, ",\"reservable\":") && unsigned_number(&b, s->memory.reservable_bytes) && lit(&b, "},\"cpu\":{\"cores\":") &&
           signed_number(&b, s->cores) && lit(&b, ",\"systemLoad\":") && real_number(&b, s->system_load) && (v1 ? lit(&b, ",\"processLoad\":") : lit(&b, ",\"lavalinkLoad\":")) &&
           real_number(&b, s->process_load) && lit(&b, "},\"frameStats\":") &&
           (s->has_frame_stats ? lit(&b, "{\"sent\":") && signed_number(&b, s->frames_sent) && lit(&b, ",\"nulled\":") && signed_number(&b, s->frames_nulled) &&
                                 lit(&b, ",\"deficit\":") && signed_number(&b, s->frames_deficit) && byte(&b, '}')
                               : lit(&b, "null")) &&
           byte(&b, '}');
 return finish(out, &b, ok);
}
bool write_error(int status, strview reason, strview message, strview path, int64_t time_ms, jsonreply *out) {
 jsonreply b = {};
 bool ok = lit(&b, "{\"timestamp\":") && signed_number(&b, time_ms) && lit(&b, ",\"status\":") && signed_number(&b, status) && lit(&b, ",\"error\":") && string(&b, reason) &&
           lit(&b, ",\"message\":") && string(&b, message) && lit(&b, ",\"path\":") && string(&b, path) && byte(&b, '}');
 return finish(out, &b, ok);
}
bool discord_id_valid(strview id) {
 if(!id.size || id.size > 20 || id.data[0] == '0') return false;
 uint64_t value;
 return ascii_uint(id.data, id.size, 10, UINT64_MAX, &value) && value != 0;
}
bool json_text_list(jsonreply *buffer, const strview *values, size_t count) {
 if(!byte(buffer, '[')) return false;
 for(size_t index = 0; index < count; ++index)
  if((index && !byte(buffer, ',')) || !string(buffer, values[index])) return false;
 return byte(buffer, ']');
}
bool json_info_features(jsonreply *buffer, const infoview *info) {
 bool first = true;
 bool ok = byte(buffer, '[');
 if(ok && info->audio_levels) {
  ok = lit(buffer, "\"audioLevels\"");
  first = false;
 }
 if(ok && info->resolver_health) {
  ok = (first || byte(buffer, ',')) && lit(buffer, "\"health\"");
  first = false;
 }
 if(ok && info->lyrics) ok = (first || byte(buffer, ',')) && lit(buffer, "\"lyrics\"");
 return ok && byte(buffer, ']');
}
bool write_info(const infoview *info, jsonreply *out) {
 jsonreply buffer = {};
 const bool ok = lit(&buffer, "{\"version\":\"" appver "\",\"git\":{\"branch\":") && string(&buffer, info->git_branch) && lit(&buffer, ",\"commit\":") &&
                 string(&buffer, info->git_commit) && lit(&buffer, "},\"sources\":") && json_text_list(&buffer, info->managers, info->manager_count) &&
                 lit(&buffer, ",\"filters\":") && json_text_list(&buffer, info->filters, info->filter_count) && lit(&buffer, ",\"features\":") &&
                 json_info_features(&buffer, info) && byte(&buffer, '}');
 return finish(out, &buffer, ok);
}
