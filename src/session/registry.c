// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include <stddefer.h>
#include "expiry.h"
#include "log/log.h"
#include <stdlib.h>
#include <string.h>
static bool is_playing(const plr *player) { return player->playing && !player->paused && player->voice_status.connected; }
static void adjust_playing(Registry *registry, bool before, const plr *after) {
 bool playing = is_playing(after);
 if(playing && !before) ++registry->playing_count;
 else if(!playing && before) --registry->playing_count;
}
static sess **find_session_hashed(Registry *registry, strview id, uint64_t hash) {
 sess **slot = &registry->buckets[(size_t)hash & (registry->bucket_count - 1U)];
 while(*slot && !text_equal((*slot)->id, id)) slot = &(*slot)->next;
 return slot;
}
[[nodiscard]] static sess **find_session_slot(Registry *registry, strview id) { return find_session_hashed(registry, id, text_hash(id)); }
[[nodiscard]] static sess *find_session(Registry *registry, strview id, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 return *find_session_slot(registry, id);
}
static size_t find_player_slot(const sess *session, strview guild_id) {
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
 plr **players = grow_array(session->players, &session->player_capacity, required, 4, SIZE_MAX, sizeof(*players));
 if(!players) return false;
 session->players = players;
 return true;
}
static plr *find_player(sess *session, strview guild_id) {
 if(!session) return nullptr;
 const size_t slot = find_player_slot(session, guild_id);
 return slot < session->player_count && text_equal(session->players[slot]->guild_id, guild_id) ? session->players[slot] : nullptr;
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
 *registry = (Registry){.capacity = capacity, .bucket_count = bucket_count, .expiries = registry->buckets + bucket_count, .next_track_gen = 1, .next_voice_gen = 1};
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
 *session = (sess){.id = text_copyz(session->keys, id), .user_id = text_copyz(user, user_id), .settings.timeout_seconds = 60, .connected = true, .heap_index = SIZE_MAX};
 *slot = session;
 ++registry->session_count;
 return registry_ok;
}
bool registry_resume(Registry *registry, strview id, strview user_id, uint64_t now_ms) {
 sess *session = find_session(registry, id, now_ms);
 if(!session || !text_equal(session->user_id, user_id) || session->connected || !session->settings.resuming) return false;
 expiry_remove(registry, session);
 session->connected = true;
 return true;
}
int64_t registry_drop(Registry *registry, strview id, uint64_t now_ms) {
 sess **slot = find_session_slot(registry, id);
 sess *session = *slot;
 if(!session || !session->connected) return 0;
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
 const sess *session = find_session(registry, id, now_ms);
 return session ? session->user_id : (strview){};
}
bool registry_exists(Registry *registry, strview id, uint64_t now_ms) { return registry_has_hashed(registry, id, text_hash(id), now_ms); }
bool registry_has_hashed(Registry *registry, strview id, uint64_t hash, uint64_t now_ms) {
 registry_prune(registry, now_ms);
 return *find_session_hashed(registry, id, hash) != nullptr;
}
size_t registry_size(Registry *registry) { return registry->session_count; }
void registry_counts(Registry *registry, size_t *players, size_t *playing) {
 *players = registry->player_count;
 *playing = registry->playing_count;
}
static plr *lookup_player(Registry *registry, strview session_id, strview guild_id, uint64_t now_ms) { return find_player(find_session(registry, session_id, now_ms), guild_id); }
const plr *registry_peek(Registry *registry, strview session_id, strview guild_id, uint64_t now_ms) { return lookup_player(registry, session_id, guild_id, now_ms); }
registry_rc registry_peek_all(Registry *registry, strview session_id, uint64_t now_ms, plr *const **out, size_t *count) {
 *count = 0;
 sess *session = find_session(registry, session_id, now_ms);
 if(!session) return reg_not_found;
 *out = session->players;
 *count = session->player_count;
 return registry_ok;
}
static bool apply_patch(plr *player, const plrpatch *patch) {
 if(patch->set_volume) player->volume = patch->volume;
 if(patch->set_bitrate) player->bitrate = patch->bitrate;
 if(patch->set_filter_ramp) player->filter_ramp = patch->filter_ramp;
 if(patch->set_seek_ramp) player->seek_ramp = patch->seek_ramp;
 if(patch->set_pause_ramp) player->pause_ramp = patch->pause_ramp;
 if(patch->set_next_track && !store_text_copy(patch->next_encoded, &player->next_encoded)) return false;
 if(patch->set_filters) player->filters = patch->filters;
 if(patch->set_audio_levels && player->audio_levels != patch->audio_levels) {
  player->audio_levels = patch->audio_levels;
  ++player->levels_gen;
 }
 if(patch->set_paused || (patch->set_track && !patch->track)) {
  bool paused = patch->set_paused && patch->paused;
  if(player->paused != paused) {
   player->paused = paused;
   ++player->pause_gen;
  }
 }
 if(patch->set_voice) {
  player->voice_status = (voicestatus){.ping_ms = -1};
  player->playing = false;
  if(patch->voice && !store_voice_copy(player, patch->voice)) return false;
 }
 if(patch->set_track && patch->track) {
  if(!store_track_copy(player, patch)) return false;
  player->position_ms = patch->track->position_ms;
 }
 if(patch->user_data_json.size && player->track && !store_text_copy(patch->user_data_json, &player->user_data_json)) return false;
 if(patch->set_end_time && player->track) player->end_time_ms = patch->end_time_ms;
 if(patch->set_position) {
  ++player->seek_generation;
  player->seek_to_ms = patch->position_ms;
  player->position_ms = patch->position_ms;
 }
 return true;
}
registry_rc registry_set_player(Registry *registry, strview session_id, strview guild_id, const plrpatch *patch, uint64_t now_ms, plr **out) {
 *out = nullptr;
 sess *session = find_session(registry, session_id, now_ms);
 if(!session) return reg_not_found;
 size_t slot = find_player_slot(session, guild_id);
 bool create = slot == session->player_count || !text_equal(session->players[slot]->guild_id, guild_id);
 plr *previous = create ? nullptr : session->players[slot];
 bool bump_track = patch->set_track || (previous && previous->track && (patch->set_position || patch->set_voice));
 const bool stage_in_place = !create && !patch->set_track && !patch->set_voice && !patch->set_next_track && patch->user_data_json.size == 0;
 plr staged;
 if(stage_in_place) {
  staged = *previous;
 } else if(create) {
  staged = (plr){.guild_id = guild_id, .volume = 100, .filter_ramp = -1, .seek_ramp = -1, .pause_ramp = -1, .voice_status = {.ping_ms = -1}};
 }
 plr *replacement = stage_in_place ? &staged : store_clone(create ? &staged : previous, patch);
 if(!replacement) return registry_nomem;
 defer {
  if(!stage_in_place) player_free(replacement);
 }
 if(!apply_patch(replacement, patch)) return registry_nomem;
 if(bump_track) {
  replacement->track_gen = registry->next_track_gen;
  replacement->playing = false;
 }
 if(patch->set_voice) replacement->voice_gen = registry->next_voice_gen;
 if(patch->set_track) {
  replacement->src_rev = replacement->track_gen;
  replacement->track_started = false;
  replacement->play_ms = replacement->paused ? 0 : now_ms;
 }
 if(patch->set_position || patch->set_track) replacement->seek_ms = patch->set_position ? now_ms : 0;
 plr *snapshot = store_clone(replacement, nullptr);
 if(!snapshot || (create && !reserve_slots(session, session->player_count + 1U))) {
  player_free(snapshot);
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
 if(bump_track) ++registry->next_track_gen;
 if(patch->set_voice) ++registry->next_voice_gen;
 adjust_playing(registry, was_playing, replacement);
 replacement = previous;
 *out = snapshot;
 return registry_ok;
}
static plr *matching_track(plr *player, uint64_t generation) { return player != nullptr && player->track && player->track_gen == generation ? player : nullptr; }
static const plr *apply_voice_status(Registry *registry, plr *player, uint64_t generation, const voicestatus *status) {
 if(!player || !player->voice || player->voice_gen != generation) return nullptr;
 bool was_playing = is_playing(player);
 player->voice_status = status->connected ? *status : (voicestatus){.ping_ms = -1};
 if(player->voice_status.ping_ms < 0) player->voice_status.ping_ms = -1;
 if(!player->voice_status.connected) player->playing = false;
 adjust_playing(registry, was_playing, player);
 return player;
}
const plr *registry_set_voice(Registry *registry, strview session_id, strview guild_id, uint64_t generation, const voicestatus *status, uint64_t now_ms) {
 return apply_voice_status(registry, lookup_player(registry, session_id, guild_id, now_ms), generation, status);
}
static void apply_playing(Registry *registry, plr *player, bool playing) {
 bool was_playing = is_playing(player);
 player->playing = playing;
 adjust_playing(registry, was_playing, player);
}
static int64_t clamp_position(const plr *player, int64_t position) {
 const trackref *track = &player->track->view;
 if(!track->seekable) return position < 0 ? 0 : position;
 if(track->has_source_range) return clamp_ms(position, track->source_start_ms, track->source_end_ms - 1);
 return clamp_ms(position, 0, track->length_ms);
}
void registry_set_position(Registry *registry, strview session_id, strview guild_id, uint64_t generation, int64_t position_ms, uint64_t now_ms) {
 plr *player = matching_track(lookup_player(registry, session_id, guild_id, now_ms), generation);
 if(player) player->position_ms = clamp_position(player, position_ms);
}
void registry_started(Registry *registry, strview session_id, strview guild_id, uint64_t generation, uint64_t now_ms) {
 sess *session = find_session(registry, session_id, now_ms);
 plr *player = matching_track(find_player(session, guild_id), generation);
 if(!player) return;
 player->position_ms = clamp_position(player, player->position_ms);
 if(session->connected) player->track_started = true;
}
static void update_track_state(Registry *registry, plr *track, int64_t position, bool playing) {
 if(!track) return;
 track->position_ms = clamp_position(track, position);
 apply_playing(registry, track, playing);
}
void registry_stuck(Registry *registry, strview session_id, strview guild_id, uint64_t generation, int64_t position_ms, uint64_t now_ms) {
 plr *player = matching_track(lookup_player(registry, session_id, guild_id, now_ms), generation);
 update_track_state(registry, player, position_ms, true);
}
const plr *registry_apply(Registry *registry, strview session_id, strview guild_id, const regupdate *update, uint64_t now_ms) {
 plr *player = lookup_player(registry, session_id, guild_id, now_ms);
 plr *track = matching_track(player, update->track_gen);
 update_track_state(registry, track, update->position_ms, update->playing);
 apply_voice_status(registry, player, update->voice_gen, &update->voice_status);
 return player;
}
bool registry_newer_seek(Registry *registry, strview session_id, strview guild_id, uint64_t src_rev, uint64_t seek_generation, uint64_t now_ms) {
 const plr *player = lookup_player(registry, session_id, guild_id, now_ms);
 return player != nullptr && player->track && player->src_rev == src_rev && player->seek_generation != seek_generation;
}
bool clear_finished(Registry *registry, strview session_id, strview guild_id, uint64_t generation, uint64_t now_ms) {
 plr *player = matching_track(lookup_player(registry, session_id, guild_id, now_ms), generation);
 if(!player) return false;
 apply_playing(registry, player, false);
 player->track_started = false;
 store_clear_track(player);
 return true;
}
registry_rc registry_del_player(Registry *registry, strview session_id, strview guild_id, uint64_t now_ms) {
 sess *session = find_session(registry, session_id, now_ms);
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
