// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../protocol/track-codec.h"
#include "../audio.h"
#include "../media/media.h"
#include <stddef.h>
#include <stdint.h>
static constexpr size_t registry_cap = 4096;
static constexpr size_t max_players = 4096;
static constexpr size_t session_players = 256;
static inline int64_t clamp_ms(int64_t value, int64_t minimum, int64_t maximum) { return value < minimum ? minimum : value > maximum ? maximum : value; }
typedef struct Registry Registry;
typedef enum registry_rc { registry_ok = 0, reg_not_found, reg_rejected, registry_nomem, reg_invalid } registry_rc;
typedef struct sess_settings {
 bool resuming;
 int64_t timeout_seconds;
} sess_settings;
typedef struct sesspatch {
 bool set_resuming;
 bool resuming;
 bool set_timeout;
 int64_t timeout_seconds;
} sesspatch;
typedef struct voicestate {
 strview token;
 strview session_id;
 strview endpoint;
 strview channel_id;
 char *storage;
} voicestate;
typedef struct voicestatus {
 bool connected;
 bool ready;
 bool awaiting_dave;
 int64_t ping_ms;
 uint16_t close_code;
 uint32_t failure;
} voicestatus;
typedef struct trackrange {
 bool present;
 int64_t start_ms;
 int64_t end_ms;
} trackrange;
static inline bool range_equal(trackrange a, trackrange b) { return a.present == b.present && (!a.present || (a.start_ms == b.start_ms && a.end_ms == b.end_ms)); }
static inline trackrange range_limits(trackrange range, int64_t maximum) {
 range.start_ms = clamp_ms(range.start_ms, 0, maximum);
 range.end_ms = clamp_ms(range.end_ms, range.start_ms, maximum);
 if(range.end_ms > range.start_ms) --range.end_ms;
 return range;
}
typedef struct plr {
 strview guild_id;
 int volume;
 int bitrate;
 int filter_ramp;
 int seek_ramp;
 int pause_ramp;
 filter_values filters;
 bool paused;
 uint64_t pause_gen;
 bool audio_levels;
 uint64_t levels_gen;
 bool has_track;
 trackref track;
 struct track_data *track_data;
 strview encoded_track;
 strview wanted_rendition;
 strview user_data_json;
 strview next_encoded;
 uint64_t first_track_gen;
 uint64_t track_gen;
 uint64_t src_rev;
 uint64_t started_gen;
 uint64_t done_gen;
 bool done_error_sent;
 bool has_voice;
 voicestate voice;
 uint64_t voice_gen;
 int64_t position_ms;
 uint64_t seek_generation;
 uint64_t play_ms, seek_ms;
 int64_t seek_to_ms;
 int64_t end_time_ms;
 trackrange source_range;
 voicestatus voice_status;
 bool playing;
} plr;
typedef struct plrpatch {
 bool set_volume;
 int volume;
 bool set_bitrate;
 int bitrate;
 bool set_filter_ramp;
 int filter_ramp;
 bool set_seek_ramp;
 int seek_ramp;
 bool set_pause_ramp;
 int pause_ramp;
 bool set_next_track;
 strview next_encoded;
 bool set_filters;
 filter_values filters;
 bool set_paused;
 bool paused;
 bool set_audio_levels;
 bool audio_levels;
 bool set_track;
 const trackref *track;
 strview encoded_track;
 strview wanted_rendition;
 strview user_data_json;
 bool set_voice;
 const voicestate *voice;
 bool set_position;
 int64_t position_ms;
 bool set_end_time;
 int64_t end_time_ms;
} plrpatch;
typedef struct track_end {
 uint64_t src_rev;
 uint64_t seek_generation;
 strview encoded_track;
 strview user_data_json;
 int64_t position_ms;
 uint64_t track_gen;
} track_end;
typedef struct plrupdate {
 strview guild_id;
 int64_t position_ms;
 int64_t sent_at_ms;
 double rate;
 voicestatus voice_status;
} plrupdate;
[[nodiscard]] Registry *registry_create(size_t capacity);
void registry_free(Registry *registry);
void registry_prune(Registry *registry, uint64_t now_ms);
registry_rc registry_new_session(Registry *registry, strview id, strview user_id, uint64_t now_ms);
bool registry_resume(Registry *registry, strview id, strview user_id, uint64_t now_ms);
int64_t registry_drop(Registry *registry, strview id, uint64_t now_ms);
registry_rc registry_setup(Registry *registry, strview id, sesspatch patch, uint64_t now_ms, sess_settings *out);
strview registry_user_id(Registry *registry, strview id, uint64_t now_ms);
bool registry_exists(Registry *registry, strview id, uint64_t now_ms);
uint64_t reg_session_hash(strview id);
bool registry_has_hashed(Registry *registry, strview id, uint64_t hash, uint64_t now_ms);
size_t registry_size(Registry *registry);
void registry_counts(Registry *registry, size_t *players, size_t *playing);
[[nodiscard]] const plr *registry_peek(Registry *registry, strview session_id, strview guild_id, uint64_t now_ms);
registry_rc registry_peek_all(Registry *registry, strview session_id, uint64_t now_ms, plr *const **out, size_t *count);
void player_free(plr *player);
void end_snapshot_free(track_end *snapshot);
bool registry_can_accept(Registry *registry, strview session_id, strview guild_id, uint64_t now_ms);
registry_rc registry_set_player(Registry *registry, strview session_id, strview guild_id, const plrpatch *patch, uint64_t now_ms, plr **out);
bool registry_set_voice(Registry *registry, strview session_id, strview guild_id, uint64_t generation, const voicestatus *status, uint64_t now_ms);
void registry_set_position(Registry *registry, strview session_id, strview guild_id, strview encoded, uint64_t generation, int64_t position_ms, uint64_t now_ms);
void registry_started(Registry *registry, strview session_id, strview guild_id, strview encoded, uint64_t generation, trackrange range, uint64_t now_ms);
void registry_stuck(Registry *registry, strview session_id, strview guild_id, strview encoded, uint64_t generation, trackrange range, int64_t position_ms, uint64_t now_ms);
typedef struct regupdate {
 strview encoded;
 uint64_t track_gen;
 trackrange source_range;
 int64_t position_ms;
 bool playing;
 uint64_t voice_gen;
 voicestatus voice_status;
} regupdate;
[[nodiscard]] const plr *registry_apply(Registry *registry, strview session_id, strview guild_id, const regupdate *update, uint64_t now_ms);
bool registry_newer_seek(Registry *registry, strview session_id, strview guild_id, uint64_t src_rev, uint64_t seek_generation, uint64_t now_ms);
bool clear_finished(Registry *registry, strview session_id, strview guild_id, strview encoded, uint64_t generation, uint64_t now_ms);
bool registry_claim_end_error(Registry *registry, strview session_id, strview guild_id, uint64_t generation, uint64_t now_ms);
registry_rc registry_del_player(Registry *registry, strview session_id, strview guild_id, uint64_t now_ms);
