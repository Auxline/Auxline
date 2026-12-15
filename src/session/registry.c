// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "expiry.h"
#include "../media/media.h"
#include "log/log.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
static bool is_playing(const plr *player) { return player->playing && !player->paused && player->voice_status.connected; }
static void adjust_playing(Registry *registry, bool before, const plr *after) {
 bool playing = is_playing(after);
 if(playing && !before) ++registry->playing_count;
 else if(!playing && before) --registry->playing_count;
}
uint64_t reg_session_hash(strview id) { return text_hash(id); }
static sess **find_session_hashed(Registry *registry, strview id, uint64_t hash) {
 sess **slot = &registry->buckets[(size_t)hash & (registry->bucket_count - 1U)];
 while(*slot && !text_equal((*slot)->id, id)) slot = &(*slot)->next;
 return slot;
}
[[nodiscard]] static sess **find_session_slot(Registry *registry, strview id) { return find_session_hashed(registry, id, reg_session_hash(id)); }
[[nodiscard]] static sess *find_session(Registry *registry, strview id) { return *find_session_slot(registry, id); }
static size_t find_player_slot(const sess *session, strview guild_id) {
 if(!session) return SIZE_MAX;
 size_t first = 0;
 size_t last = session->player_count;
 while(first < last) {
  size_t middle = first + (last - first) / 2;
  if(text_compare(session->players[middle]->guild_id, guild_id) < 0) first = middle + 1;
  else last = middle;
 }
 return first;
}
static bool reserve_slots(sess *session, size_t required) {
 if(required <= session->player_capacity) return true;
 plr **players = grow_array(session->players, &session->player_capacity, required, 4, session_players, sizeof(*players));
 if(!players) return false;
 session->players = players;
 return true;
}
static plr *find_player(sess *session, strview guild_id) {
 size_t slot = find_player_slot(session, guild_id);
 if(slot == SIZE_MAX || slot == session->player_count || !text_equal(session->players[slot]->guild_id, guild_id)) return nullptr;
 return session->players[slot];
}
static void session_free(sess *session) {
 for(size_t i = 0; i < session->player_count; ++i) player_free(session->players[i]);
 free(session->players);
 free(session);
}
static void erase_session(Registry *registry, sess **slot) {
 sess *session = *slot;
 expiry_remove(registry, session);
 *slot = session->next;
 --registry->session_count;
 registry->player_count -= session->player_count;
 for(size_t i = 0; i < session->player_count; ++i)
  if(is_playing(session->players[i])) --registry->playing_count;
 session_free(session);
}
Registry *registry_create(size_t capacity) {
 size_t bucket_count = 1;
 while(bucket_count < capacity * 2U) bucket_count *= 2;
 Registry *registry = calloc(1, sizeof(Registry) + (bucket_count + capacity) * sizeof(sess *));
 if(!registry) return nullptr;
 *registry =
 (Registry){.capacity = capacity, .bucket_count = bucket_count, .expiries = registry->buckets + bucket_count, .next_track_gen = 1, .next_src_rev = 1, .next_voice_gen = 1};
 return registry;
}
void registry_free(Registry *registry) {
 if(!registry) return;
 for(size_t i = 0; i < registry->bucket_count; ++i) {
  sess *session = registry->buckets[i];
  while(session) {
   sess *next = session->next;
   session_free(session);
   session = next;
  }
 }
 free(registry);
}
void registry_prune(Registry *registry, uint64_t now_ms) {
 while(registry->expiry_count && registry->expiries[0]->deadline <= now_ms) {
  sess *session = registry->expiries[0];
  sess **slot = find_session_slot(registry, session->id);
  if(*slot != session) return;
  log_line(log_info, "session", "expired · %.4s · %zu player%s removed", session->id.data, session->player_count, session->player_count == 1 ? "" : "s");
  erase_session(registry, slot);
 }
}
registry_rc registry_new_session(Registry *registry, strview id, strview user_id, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 if(registry->session_count >= registry->capacity) return reg_rejected;
 sess **slot = find_session_slot(registry, id);
 if(*slot) return reg_rejected;
 sess *session = calloc(1, sizeof(*session) + id.size + user_id.size + 2U);
 if(!session) return registry_nomem;
 char *user = session->keys + id.size + 1U;
 *session = (sess){.id = {session->keys, id.size}, .user_id = {user, user_id.size}, .settings.timeout_seconds = 60, .connected = true, .heap_index = SIZE_MAX};
 memcpy(session->keys, id.data, id.size);
 memcpy(user, user_id.data, user_id.size);
 *slot = session;
 ++registry->session_count;
 return registry_ok;
}
bool registry_resume(Registry *registry, strview id, strview user_id, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 sess *session = find_session(registry, id);
 if(!session || !text_equal(session->user_id, user_id) || session->connected || !session->settings.resuming) return false;
 expiry_remove(registry, session);
 session->connected = true;
 return true;
}
int64_t registry_drop(Registry *registry, strview id, uint64_t now_ms) {
 sess **slot = find_session_slot(registry, id);
 if(!*slot || !(*slot)->connected) return 0;
 sess *session = *slot;
 if(!session->settings.resuming || session->settings.timeout_seconds <= 0) {
  erase_session(registry, slot);
  return 0;
 }
 session->connected = false;
 session->dropped_at = now_ms;
 session->deadline = expires_at(now_ms, session->settings.timeout_seconds);
 expiry_insert(registry, session);
 return session->settings.timeout_seconds;
}
registry_rc registry_setup(Registry *registry, strview id, sesspatch patch, uint64_t now_ms, sess_settings *out) {
 if(patch.set_timeout && (patch.timeout_seconds < 0 || patch.timeout_seconds > 86400)) return reg_invalid;
 registry_prune(registry, now_ms);
 sess **slot = find_session_slot(registry, id);
 if(!*slot) return reg_not_found;
 sess *session = *slot;
 sess_settings settings = session->settings;
 if(patch.set_resuming) settings.resuming = patch.resuming;
 if(patch.set_timeout) settings.timeout_seconds = patch.timeout_seconds;
 *out = settings;
 if(!session->connected) {
  uint64_t deadline = expires_at(session->dropped_at, settings.timeout_seconds);
  if(!settings.resuming || settings.timeout_seconds <= 0 || deadline <= now_ms) {
   erase_session(registry, slot);
   return registry_ok;
  }
  if(deadline != session->deadline) {
   expiry_remove(registry, session);
   session->deadline = deadline;
   expiry_insert(registry, session);
  }
 }
 session->settings = settings;
 return registry_ok;
}
strview registry_user_id(Registry *registry, strview id, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 const sess *session = find_session(registry, id);
 return session ? session->user_id : (strview){};
}
bool registry_exists(Registry *registry, strview id, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 return find_session(registry, id) != nullptr;
}
bool registry_has_hashed(Registry *registry, strview id, uint64_t hash, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 return *find_session_hashed(registry, id, hash) != nullptr;
}
size_t registry_size(Registry *registry) { return registry->session_count; }
void registry_counts(Registry *registry, size_t *players, size_t *playing) {
 *players = registry->player_count;
 *playing = registry->playing_count;
}
static plr *lookup_player(Registry *registry, strview session_id, strview guild_id, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 return find_player(find_session(registry, session_id), guild_id);
}
const plr *registry_peek(Registry *registry, strview session_id, strview guild_id, uint64_t now_ms) { return lookup_player(registry, session_id, guild_id, now_ms); }
registry_rc registry_peek_all(Registry *registry, strview session_id, uint64_t now_ms, plr *const **out, size_t *count) {
 *count = 0;
 registry_prune(registry, now_ms);
 sess *session = find_session(registry, session_id);
 if(!session) return reg_not_found;
 *out = session->players;
 *count = session->player_count;
 return registry_ok;
}
bool registry_can_accept(Registry *registry, strview session_id, strview guild_id, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 sess *session = find_session(registry, session_id);
 return session != nullptr && (find_player(session, guild_id) || (registry->player_count < max_players && session->player_count < session_players));
}
static uint64_t advance_gen(uint64_t generation) { return generation == UINT64_MAX ? 1 : generation + 1; }
static bool channel_mix_valid(const stereomix *mix) {
 return isfinite(mix->left_to_left) && mix->left_to_left >= 0.0f && mix->left_to_left <= 1.0f && isfinite(mix->left_to_right) && mix->left_to_right >= 0.0f &&
        mix->left_to_right <= 1.0f && isfinite(mix->right_to_left) && mix->right_to_left >= 0.0f && mix->right_to_left <= 1.0f && isfinite(mix->right_to_right) &&
        mix->right_to_right >= 0.0f && mix->right_to_right <= 1.0f;
}
static bool equalizer_valid(const float gains[eq_bands]) {
 for(size_t i = 0; i < eq_bands; ++i)
  if(!valid_gain(gains[i])) return false;
 return true;
}
static bool patch_valid(const plrpatch *patch) {
 if((patch->set_volume && (patch->volume < 0 || patch->volume > 1000)) || (patch->set_bitrate && (patch->bitrate < opus_min_bps || patch->bitrate > opus_max_bps)) ||
    (patch->set_filter_ramp && (patch->filter_ramp < 0 || patch->filter_ramp > 2000)) || (patch->set_seek_ramp && (patch->seek_ramp < 0 || patch->seek_ramp > 2000)) ||
    (patch->set_pause_ramp && (patch->pause_ramp < 0 || patch->pause_ramp > 1000)) || (patch->set_next_track && !text_fits(patch->next_encoded, encoded_limit)) ||
    (patch->set_track && patch->track &&
     (!store_track_ok(patch->track) || !text_fits(patch->encoded_track, encoded_limit) || !patch->encoded_track.size || !text_fits(patch->wanted_rendition, 256))) ||
    !text_fits(patch->user_data_json, (64UL * 1024UL)) ||
    (patch->set_voice && patch->voice &&
     (!patch->voice->token.size || !patch->voice->session_id.size || !text_fits(patch->voice->endpoint, 512) || !text_fits(patch->voice->channel_id, 20) ||
      patch->voice->token.size > 4096 || patch->voice->session_id.size > 512)) ||
    (patch->set_filters && (!isfinite(patch->filters.smoothing) || !channel_mix_valid(&patch->filters.channel_mix) || !equalizer_valid(patch->filters.gains) ||
                            !isfinite(patch->filters.rotation) || !valid_modulation(patch->filters.vibrato.frequency, patch->filters.vibrato.depth) ||
                            patch->filters.vibrato.frequency > 14.0f || !valid_modulation(patch->filters.tremolo.frequency, patch->filters.tremolo.depth) ||
                            !valid_distortion(&patch->filters.distortion) || ((patch->filters.present & (1U << time_filter)) && !ts_valid(patch->filters.timescale)))))
  return false;
 return true;
}
static bool apply_patch(plr *player, const plrpatch *patch, uint64_t *next_track, uint64_t *next_source, uint64_t *next_voice) {
 bool track_started = player->started_gen != 0 && player->started_gen == player->track_gen;
 if(patch->set_track) player->src_rev = (*next_source)++;
 if(patch->set_track || (player->has_track && (patch->set_position || patch->set_voice))) {
  player->track_gen = (*next_track)++;
  player->started_gen = !patch->set_track && track_started ? player->track_gen : 0;
  if(patch->set_track ? patch->track != nullptr : patch->set_position) {
   player->done_gen = player->track_gen;
   player->done_error_sent = false;
  }
  player->playing = false;
 }
 if(patch->set_volume) player->volume = patch->volume;
 if(patch->set_bitrate) player->bitrate = patch->bitrate;
 if(patch->set_filter_ramp) player->filter_ramp = patch->filter_ramp;
 if(patch->set_seek_ramp) player->seek_ramp = patch->seek_ramp;
 if(patch->set_pause_ramp) player->pause_ramp = patch->pause_ramp;
 if(patch->set_next_track && !store_set_text(&player->next_encoded, patch->next_encoded)) return false;
 if(patch->set_filters) player->filters = patch->filters;
 if(patch->set_audio_levels && player->audio_levels != patch->audio_levels) {
  player->audio_levels = patch->audio_levels;
  player->levels_gen = advance_gen(player->levels_gen);
 }
 if(patch->set_paused || (patch->set_track && !patch->track)) {
  bool paused = patch->set_paused && patch->paused;
  if(player->paused != paused) {
   player->paused = paused;
   player->pause_gen = advance_gen(player->pause_gen);
  }
 }
 if(patch->set_voice) {
  player->voice_gen = (*next_voice)++;
  player->voice_status = (voicestatus){.ping_ms = -1};
  player->playing = false;
  store_voice_clear(&player->voice);
  player->has_voice = patch->voice != nullptr;
  if(player->has_voice && !store_voice_copy(patch->voice, &player->voice)) return false;
 }
 if(patch->set_track) {
  player->playing = false;
  store_clear_track(player);
  player->has_track = patch->track != nullptr;
  if(player->has_track) {
   if(!store_track_copy(player, patch)) return false;
   player->position_ms = patch->track->position_ms;
  }
 }
 if(patch->user_data_json.size && player->has_track && !store_set_text(&player->user_data_json, patch->user_data_json)) return false;
 if(patch->set_end_time && player->has_track) player->end_time_ms = patch->end_time_ms;
 if(patch->set_position) {
  player->seek_generation = advance_gen(player->seek_generation);
  player->seek_to_ms = patch->position_ms;
  player->position_ms = patch->position_ms;
  if(player->has_track) player->track.position_ms = patch->position_ms;
 } else if(patch->set_voice && !patch->set_track && player->has_track) {
  player->track.position_ms = player->track.seekable ? player->position_ms : 0;
 }
 return true;
}
registry_rc registry_set_player(Registry *registry, strview session_id, strview guild_id, const plrpatch *patch, uint64_t now_ms, plr **out) {
 *out = nullptr;
 if(!patch_valid(patch)) return reg_invalid;
 registry_prune(registry, now_ms);
 sess *session = find_session(registry, session_id);
 if(!session) return reg_not_found;
 size_t slot = find_player_slot(session, guild_id);
 bool create = slot == session->player_count || !text_equal(session->players[slot]->guild_id, guild_id);
 if(create && (registry->player_count >= max_players || session->player_count >= session_players)) return reg_rejected;
 plr *previous = create ? nullptr : session->players[slot];
 if(previous && !patch->set_track && patch->set_position && previous->source_range.present &&
    (previous->source_range.end_ms <= previous->source_range.start_ms || patch->position_ms < previous->source_range.start_ms ||
     patch->position_ms >= previous->source_range.end_ms))
  return reg_rejected;
 bool bump_track = patch->set_track || (previous && previous->has_track && (patch->set_position || patch->set_voice));
 if((bump_track && registry->next_track_gen == UINT64_MAX) || (patch->set_track && registry->next_src_rev == UINT64_MAX) ||
    (patch->set_voice && registry->next_voice_gen == UINT64_MAX))
  return reg_rejected;
 const bool stage_in_place = !create && !patch->set_track && !patch->set_voice && !patch->set_next_track && patch->user_data_json.size == 0;
 plr staged;
 if(stage_in_place) {
  staged = *previous;
 } else if(create) {
  staged =
  (plr){.guild_id = guild_id, .volume = 100, .filter_ramp = -1, .seek_ramp = -1, .pause_ramp = -1, .first_track_gen = registry->next_track_gen, .voice_status = {.ping_ms = -1}};
 }
 plr *replacement = stage_in_place ? &staged : store_clone_except(create ? &staged : previous, patch->set_track, patch->set_voice);
 if(!replacement) return registry_nomem;
 uint64_t next_track = registry->next_track_gen;
 uint64_t next_source = registry->next_src_rev;
 uint64_t next_voice = registry->next_voice_gen;
 if(!apply_patch(replacement, patch, &next_track, &next_source, &next_voice)) {
  if(!stage_in_place) player_free(replacement);
  return registry_nomem;
 }
 if(patch->set_track) replacement->play_ms = replacement->paused ? 0 : now_ms;
 if(patch->set_position || patch->set_track) replacement->seek_ms = patch->set_position ? now_ms : 0;
 plr *snapshot = store_clone_except(replacement, false, false);
 if(!snapshot || (create && !reserve_slots(session, session->player_count + 1U))) {
  player_free(snapshot);
  if(!stage_in_place) player_free(replacement);
  return registry_nomem;
 }
 bool was_playing = previous != nullptr && is_playing(previous);
 if(create) {
  memmove(&session->players[slot + 1U], &session->players[slot], (session->player_count - slot) * sizeof(*session->players));
  ++session->player_count;
  ++registry->player_count;
 }
 if(stage_in_place) *previous = staged;
 else session->players[slot] = replacement;
 registry->next_track_gen = next_track;
 registry->next_src_rev = next_source;
 registry->next_voice_gen = next_voice;
 adjust_playing(registry, was_playing, replacement);
 if(!stage_in_place) player_free(previous);
 *out = snapshot;
 return registry_ok;
}
static plr *matching_track(plr *player, strview encoded, uint64_t generation) {
 return player != nullptr && player->has_track && player->track_gen == generation && text_equal(player->encoded_track, encoded) ? player : nullptr;
}
static bool apply_voice_status(Registry *registry, plr *player, uint64_t generation, const voicestatus *status) {
 if(!player || !player->has_voice || player->voice_gen != generation) return false;
 voicestatus value = !status ? (voicestatus){.ping_ms = -1} : *status;
 bool was_playing = is_playing(player);
 player->voice_status = value.connected ? value : (voicestatus){.ping_ms = -1};
 if(player->voice_status.ping_ms < 0) player->voice_status.ping_ms = -1;
 if(!player->voice_status.connected) player->playing = false;
 adjust_playing(registry, was_playing, player);
 return true;
}
bool registry_set_voice(Registry *registry, strview session_id, strview guild_id, uint64_t generation, const voicestatus *status, uint64_t now_ms) {
 return apply_voice_status(registry, lookup_player(registry, session_id, guild_id, now_ms), generation, status);
}
static void apply_playing(Registry *registry, plr *player, bool playing) {
 bool was_playing = is_playing(player);
 player->playing = playing;
 adjust_playing(registry, was_playing, player);
}
static int64_t clamp_position(const plr *player, int64_t position) {
 if(player->track.stream || player->track.length_ms <= 0) return position < 0 ? 0 : position;
 const int64_t maximum = player->track.length_ms;
 trackrange range = player->source_range;
 if(!range.present || range.end_ms <= range.start_ms) return clamp_ms(position, 0, maximum);
 range = range_limits(range, maximum);
 return clamp_ms(position, range.start_ms, range.end_ms);
}
void registry_set_position(Registry *registry, strview session_id, strview guild_id, strview encoded, uint64_t generation, int64_t position_ms, uint64_t now_ms) {
 plr *player = matching_track(lookup_player(registry, session_id, guild_id, now_ms), encoded, generation);
 if(player) player->position_ms = clamp_position(player, position_ms);
}
static void apply_source_range(plr *player, uint64_t generation, trackrange range) {
 const trackref *track = &player->track;
 if((track->has_source_range && (!range.present || track->source_start_ms != range.start_ms || track->source_end_ms != range.end_ms)) ||
    (player->started_gen == generation && !range_equal(player->source_range, range)) ||
    (range.present && (range.start_ms < 0 || range.end_ms <= range.start_ms || track->stream || !track->seekable || track->length_ms <= 0 || range.end_ms > track->length_ms)))
  return;
 player->source_range = range;
 player->position_ms = clamp_position(player, player->position_ms);
}
void registry_started(Registry *registry, strview session_id, strview guild_id, strview encoded, uint64_t generation, trackrange range, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 sess *session = find_session(registry, session_id);
 plr *player = matching_track(find_player(session, guild_id), encoded, generation);
 if(!player) return;
 apply_source_range(player, generation, range);
 if(session->connected && range_equal(player->source_range, range)) player->started_gen = generation;
}
void registry_stuck(Registry *registry, strview session_id, strview guild_id, strview encoded, uint64_t generation, trackrange range, int64_t position_ms, uint64_t now_ms) {
 plr *player = matching_track(lookup_player(registry, session_id, guild_id, now_ms), encoded, generation);
 if(!player) return;
 apply_source_range(player, generation, range);
 player->position_ms = clamp_position(player, position_ms);
 apply_playing(registry, player, true);
}
const plr *registry_apply(Registry *registry, strview session_id, strview guild_id, const regupdate *update, uint64_t now_ms) {
 plr *player = lookup_player(registry, session_id, guild_id, now_ms);
 plr *track = update->encoded.size != 0 ? matching_track(player, update->encoded, update->track_gen) : nullptr;
 if(track) {
  apply_source_range(track, update->track_gen, update->source_range);
  track->position_ms = clamp_position(track, update->position_ms);
  apply_playing(registry, track, update->playing);
 }
 apply_voice_status(registry, player, update->voice_gen, &update->voice_status);
 return player;
}
bool registry_newer_seek(Registry *registry, strview session_id, strview guild_id, uint64_t src_rev, uint64_t seek_generation, uint64_t now_ms) {
 const plr *player = lookup_player(registry, session_id, guild_id, now_ms);
 return player != nullptr && player->has_track && player->src_rev == src_rev && player->seek_generation != seek_generation;
}
bool clear_finished(Registry *registry, strview session_id, strview guild_id, strview encoded, uint64_t generation, uint64_t now_ms) {
 plr *player = matching_track(lookup_player(registry, session_id, guild_id, now_ms), encoded, generation);
 if(!player) return false;
 apply_playing(registry, player, false);
 player->started_gen = 0;
 player->done_gen = 0;
 player->done_error_sent = false;
 store_clear_track(player);
 return true;
}
static bool takes_track_error(const plr *player, uint64_t generation) {
 return player != nullptr && !player->done_error_sent && player->done_gen && generation >= player->done_gen && generation >= player->first_track_gen &&
        (player->has_track ? generation <= player->track_gen : generation < player->track_gen);
}
bool registry_claim_end_error(Registry *registry, strview session_id, strview guild_id, uint64_t generation, uint64_t now_ms) {
 plr *player = lookup_player(registry, session_id, guild_id, now_ms);
 if(!takes_track_error(player, generation)) return false;
 player->done_error_sent = true;
 return true;
}
registry_rc registry_del_player(Registry *registry, strview session_id, strview guild_id, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 sess *session = find_session(registry, session_id);
 if(!session) return reg_not_found;
 size_t slot = find_player_slot(session, guild_id);
 if(slot == session->player_count || !text_equal(session->players[slot]->guild_id, guild_id)) return registry_ok;
 plr *player = session->players[slot];
 memmove(&session->players[slot], &session->players[slot + 1U], (session->player_count - slot - 1U) * sizeof(*session->players));
 --session->player_count;
 if(!session->player_count) {
  free(session->players);
  session->players = nullptr;
  session->player_capacity = 0;
 }
 if(is_playing(player)) --registry->playing_count;
 --registry->player_count;
 player_free(player);
 return registry_ok;
}
