// SPDX-License-Identifier: Apache-2.0
#include "store.h"
#include "text-pack.h"
#include <stdatomic.h>
#include <stdlib.h>
bool store_text_copy(strview source, strview *out) {
 char *data = source.size ? malloc(source.size + 1U) : nullptr;
 if(source.size && !data) return false;
 *out = data ? text_copyz(data, source) : (strview){};
 return true;
}
static void retain_track(track_data *track) { atomic_fetch_add_explicit(&track->refs, 1, memory_order_relaxed); }
static void release_track(track_data *track) {
 if(track && atomic_fetch_sub_explicit(&track->refs, 1, memory_order_acq_rel) == 1) free(track);
}
bool store_track_copy(plr *player, const plrpatch *patch) {
 trackref copy = *patch->track;
 strview encoded = patch->encoded_track, rendition = patch->wanted_rendition;
 strview *fields[] = {&copy.title, &copy.author, &copy.identifier, &copy.source_name, &copy.uri, &copy.artwork_url, &copy.isrc, &encoded, &rendition};
 track_data *data = pack_text(sizeof(*data), fields, _Countof(fields), true);
 if(!data) return false;
 atomic_init(&data->refs, 1);
 data->view = copy;
 data->encoded = encoded;
 data->rendition = rendition;
 player->track = data;
 return true;
}
bool store_voice_copy(plr *player, const voicestate *source) {
 voicestate copy = *source;
 strview *fields[] = {&copy.token, &copy.session_id, &copy.endpoint, &copy.channel_id};
 voice_data *data = pack_text(sizeof(*data), fields, _Countof(fields), true);
 if(!data) return false;
 atomic_init(&data->refs, 1);
 data->view = copy;
 player->voice = data;
 return true;
}
void store_clear_track(plr *player) {
 release_track(player->track);
 text_free(player->user_data_json);
 player->track = nullptr;
 player->user_data_json = (strview){};
 player->position_ms = 0;
 player->end_time_ms = 0;
}
void player_free(plr *player) {
 if(!player) return;
 text_free(player->next_encoded);
 store_clear_track(player);
 if(player->voice && atomic_fetch_sub_explicit(&player->voice->refs, 1, memory_order_acq_rel) == 1) free(player->voice);
 free(player);
}
[[nodiscard]] plr *store_clone(const plr *source, const plrpatch *patch) {
 plr *player = malloc(sizeof(*player) + source->guild_id.size + 1U);
 if(!player) return nullptr;
 *player = *source;
 player->guild_id = text_copyz((char *)(player + 1), source->guild_id);
 player->user_data_json = player->next_encoded = (strview){};
 if(patch && patch->set_track) {
  player->track = nullptr;
  player->position_ms = 0;
  player->end_time_ms = 0;
 } else if(player->track) retain_track(player->track);
 if(patch && patch->set_voice) player->voice = nullptr;
 else if(player->voice) atomic_fetch_add_explicit(&player->voice->refs, 1, memory_order_relaxed);
 if((patch && !patch->set_next_track && !store_text_copy(source->next_encoded, &player->next_encoded)) ||
    ((!patch || (!patch->set_track && !patch->user_data_json.size)) && !store_text_copy(source->user_data_json, &player->user_data_json))) {
  player_free(player);
  return nullptr;
 }
 return player;
}
bool end_snapshot_update(track_end *snapshot, const plr *player) {
 if(!text_equal(snapshot->user_data_json, player->user_data_json)) {
  strview copy;
  if(!store_text_copy(player->user_data_json, &copy)) return false;
  text_free(snapshot->user_data_json);
  snapshot->user_data_json = copy;
 }
 if(!snapshot->track) {
  snapshot->track = player->track;
  retain_track(snapshot->track);
  snapshot->track_gen = player->track_gen;
  snapshot->src_rev = player->src_rev;
  snapshot->seek_generation = player->seek_generation;
 }
 snapshot->position_ms = player->position_ms;
 return true;
}
void end_snapshot_free(track_end *snapshot) {
 release_track(snapshot->track);
 text_free(snapshot->user_data_json);
}
