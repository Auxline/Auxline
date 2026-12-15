// SPDX-License-Identifier: Apache-2.0
#include "text-pack.h"
#include "store.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
static bool store_text_copy(strview source, strview *out) {
 *out = (strview){};
 if(!source.size) return true;
 char *data = malloc(source.size + 1U);
 if(!data) return false;
 *out = text_copyz(data, source);
 return true;
}
static void text_free_reg(strview *text) {
 free((void *)text->data);
 *text = (strview){};
}
bool store_set_text(strview *target, strview source) {
 strview copy;
 if(!store_text_copy(source, &copy)) return false;
 text_free_reg(target);
 *target = copy;
 return true;
}
bool store_track_ok(const trackref *track) {
 if(track->audio_track_count > 32 || (track->audio_track_count && !track->audio_tracks)) return false;
 const strview fields[] = {track->title, track->author, track->identifier, track->source_name, track->uri, track->artwork_url, track->isrc};
 for(size_t i = 0; i < _Countof(fields); ++i)
  if(!text_fits(fields[i], encoded_limit)) return false;
 for(size_t i = 0; i < track->audio_track_count; ++i)
  if(!text_fits(track->audio_tracks[i].id, 256) || !text_fits(track->audio_tracks[i].name, 128)) return false;
 return true;
}
static size_t text_bytes(strview text) { return text.size == 0 ? 0 : text.size + 1; }
static strview copy_text(char **next, strview text) {
 if(!text.size) return (strview){};
 char *start = *next;
 *next += text.size + 1;
 return text_copyz(start, text);
}
struct track_data {
 atomic_uint refs;
 trackopt options[];
};
bool store_track_copy(plr *player, const plrpatch *patch) {
 trackref copy = *patch->track;
 strview encoded = patch->encoded_track, rendition = patch->wanted_rendition;
 strview *fields[] = {&copy.title, &copy.author, &copy.identifier, &copy.source_name, &copy.uri, &copy.artwork_url, &copy.isrc, &encoded, &rendition};
 size_t bytes = sizeof(struct track_data) + copy.audio_track_count * sizeof(trackopt);
 for(size_t i = 0; i < _Countof(fields); ++i) bytes += text_bytes(*fields[i]);
 for(size_t i = 0; i < copy.audio_track_count; ++i) bytes += text_bytes(copy.audio_tracks[i].id) + text_bytes(copy.audio_tracks[i].name);
 struct track_data *data = malloc(bytes);
 if(!data) return false;
 atomic_init(&data->refs, 1);
 char *next = (char *)(data->options + copy.audio_track_count);
 for(size_t i = 0; i < _Countof(fields); ++i) *fields[i] = copy_text(&next, *fields[i]);
 for(size_t i = 0; i < copy.audio_track_count; ++i) {
  data->options[i] = copy.audio_tracks[i];
  data->options[i].id = copy_text(&next, data->options[i].id);
  data->options[i].name = copy_text(&next, data->options[i].name);
 }
 copy.audio_tracks = copy.audio_track_count ? data->options : nullptr;
 player->track = copy;
 player->track_data = data;
 player->encoded_track = encoded;
 player->wanted_rendition = rendition;
 return true;
}
void store_voice_clear(voicestate *voice) {
 free(voice->storage);
 *voice = (voicestate){};
}
bool store_voice_copy(const voicestate *source, voicestate *out) {
 voicestate copy = *source;
 strview *fields[] = {&copy.token, &copy.session_id, &copy.endpoint, &copy.channel_id};
 for(size_t i = 0; i < _Countof(fields); ++i)
  if(!fields[i]->size) *fields[i] = (strview){};
 if(!pack_text(&copy.storage, fields, _Countof(fields), true, false)) return false;
 *out = copy;
 return true;
}
void store_clear_track(plr *player) {
 if(player->track_data && atomic_fetch_sub_explicit(&player->track_data->refs, 1, memory_order_acq_rel) == 1) free(player->track_data);
 player->track_data = nullptr;
 player->track = (trackref){};
 player->has_track = false;
 player->encoded_track = player->wanted_rendition = (strview){};
 text_free_reg(&player->user_data_json);
 player->position_ms = 0;
 player->source_range = (trackrange){};
 player->end_time_ms = 0;
}
void player_free(plr *player) {
 if(!player) return;
 text_free_reg(&player->guild_id);
 text_free_reg(&player->next_encoded);
 store_clear_track(player);
 store_voice_clear(&player->voice);
 free(player);
}
[[nodiscard]] plr *store_clone_except(const plr *source, bool skip_track, bool skip_voice) {
 plr *player = malloc(sizeof(*player));
 if(!player) return nullptr;
 *player = *source;
 player->guild_id = player->user_data_json = player->next_encoded = (strview){};
 if(skip_track) {
  player->track = (trackref){};
  player->track_data = nullptr;
  player->encoded_track = player->wanted_rendition = (strview){};
 } else if(player->track_data) {
  atomic_fetch_add_explicit(&player->track_data->refs, 1, memory_order_relaxed);
 }
 player->voice = (voicestate){};
 if(!store_text_copy(source->guild_id, &player->guild_id) || !store_text_copy(source->next_encoded, &player->next_encoded) ||
    (!skip_track && !store_text_copy(source->user_data_json, &player->user_data_json)) || (!skip_voice && source->has_voice && !store_voice_copy(&source->voice, &player->voice))) {
  player_free(player);
  return nullptr;
 }
 return player;
}
void end_snapshot_free(track_end *snapshot) { free((void *)snapshot->encoded_track.data); }
