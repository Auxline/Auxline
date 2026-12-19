// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include "../session/registry.h"
#include "../stats/process.h"
typedef struct jsonreply {
 char *data;
 size_t size;
 size_t capacity;
} jsonreply;
typedef struct infoview {
 strview git_branch;
 strview git_commit;
 uint64_t build_time;
 uint64_t commit_time;
 const strview *managers;
 size_t manager_count;
 const strview *filters;
 size_t filter_count;
 bool audio_levels;
 bool resolver_health;
 bool lyrics;
 bool v1;
} infoview;
#include "../media/media.h"
bool response_load(const load_result_view *load, jsonreply *out);
bool reply_load_failure(media_error_code code, jsonreply *out);
void json_reply_free(jsonreply *response);
bool write_info(const infoview *info, jsonreply *out);
bool response_ready(strview session_id, bool resumed, jsonreply *out);
bool reply_player(const plr *player, int64_t time_ms, jsonreply *out);
bool reply_players(plr *const *players, size_t count, int64_t time_ms, jsonreply *out);
bool reply_player_update(const plrupdate *update, int64_t time_ms, jsonreply *out);
bool track_start_event(strview guild_id, const track_end *snapshot, jsonreply *out);
bool reply_track_end(strview guild_id, const track_end *snapshot, strview reason, jsonreply *out);
bool track_error_event(strview guild_id, const track_end *snapshot, strview message, strview severity, strview cause, jsonreply *out);
bool track_stuck_event(strview guild_id, const track_end *snapshot, uint64_t threshold_ms, jsonreply *out);
bool reply_levels(const metersnap *snapshot, strview guild_id, int64_t position_ms, jsonreply *out);
bool reply_session(sess_settings settings, jsonreply *out);
bool response_stats(const statssnap *snapshot, bool v1, bool event, jsonreply *out);
bool write_error(int status, strview reason, strview message, strview path, int64_t time_ms, jsonreply *out);
bool discord_id_valid(strview id);
