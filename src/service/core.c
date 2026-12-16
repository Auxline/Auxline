// SPDX-License-Identifier: Apache-2.0
#include "filter-names.h"
#if lavalink
#include "../compat/lavalink/lavalink.h"
#endif
#include <stddefer.h>
#include "clock.h"
#include "http-status.h"
#include "service.h"
#include "sources.h"
#include "service-state.h"
#include "decks.h"
#include "metrics.h"
#include "lyrics-live.h"
#include "player.h"
#include "route.h"
#include "../protocol/response-writer.h"
#include "voice.h"
#include "log/log.h"
#include <stdatomic.h>
#include <yyjson.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static void json_ok(route_reply *response) {
 response->status = 200;
 response->content_type = "application/json";
}
static bool reply_literal(route_reply *response, const char *content_type, const char *data, size_t size) {
 char *copy = malloc(size);
 if(!copy) return false;
 memcpy(copy, data, size);
 response->status = 200;
 response->content_type = content_type;
 response->body = (jsonreply){.data = copy, .size = size, .capacity = size};
 return true;
}
static bool response_error(route_reply *response, int status, const char *message, strview path) {
 const char *reason = status == 413 ? "Payload Too Large" : status == 414 ? "URI Too Long" : status == 431 ? "Request Header Fields Too Large" : http_reason((unsigned)status);
 if(status >= 400 && status < 500) log_line(status == 404 ? log_debug : log_warn, "http", "rejected · %d · %.*s · %s", status, (int)path.size, path.data, message);
 response->status = status;
 response->content_type = "application/json";
 return write_error(status, text_from(reason), text_from(message), path, wall_ms(), &response->body);
}
static bool sample_stats(Service *service, statssnap *snapshot) {
 size_t players = 0;
 size_t playing = 0;
 registry_counts(service->registry, &players, &playing);
 return stats_sample(service->stats, players, playing, snapshot);
}
bool stats_reply(Service *service, route_reply *response, bool v1, bool event) {
 statssnap snapshot;
 if(!sample_stats(service, &snapshot)) return false;
 core_frame_stats(service, &snapshot);
 json_ok(response);
 return response_stats(&snapshot, v1, event, &response->body);
}
static bool reply_metrics(Service *service, route_reply *response) {
 statssnap stats;
 if(!sample_stats(service, &stats)) return false;
 const size_t sessions = registry_size(service->registry);
 const packettotals voice = voice_packet_totals();
 char body[16384];
 const int header = snprintf(body, sizeof(body),
                             "# TYPE auxline_players gauge\n"
                             "auxline_players %d\n"
                             "# TYPE auxline_players_playing gauge\n"
                             "auxline_players_playing %d\n"
                             "# TYPE auxline_sessions gauge\n"
                             "auxline_sessions %zu\n"
                             "# TYPE auxline_process_cpu_ratio gauge\n"
                             "auxline_process_cpu_ratio %.9g\n"
                             "# TYPE auxline_memory_bytes gauge\n"
                             "auxline_memory_bytes{state=\"free\"} %" PRIu64 "\n"
                             "auxline_memory_bytes{state=\"used\"} %" PRIu64 "\n"
                             "auxline_memory_bytes{state=\"allocated\"} %" PRIu64 "\n"
                             "auxline_memory_bytes{state=\"reservable\"} %" PRIu64 "\n"
                             "# TYPE auxline_voice_packets_total counter\n"
                             "auxline_voice_packets_total{result=\"sent\"} %" PRIu64 "\n"
                             "auxline_voice_packets_total{result=\"lost\"} %" PRIu64 "\n"
                             "# TYPE auxline_source_resolves_total counter\n",
                             stats.players, stats.playing_players, sessions, stats.process_load, stats.memory.free_bytes, stats.memory.used_bytes, stats.memory.allocated_bytes,
                             stats.memory.reservable_bytes, voice.sent, voice.lost);
 if(header < 0 || (size_t)header >= sizeof(body)) return false;
 size_t length = (size_t)header;
 if(service->catalog) {
  for(size_t i = 0; i <= sources_len; ++i) {
   const char *source = i < sources_len ? sources_entries[i].name.data : "http";
   const resolve_tally counts = resolve_counts(service->catalog, i);
   const int written = snprintf(body + length, sizeof(body) - length,
                                "auxline_source_resolves_total{source=\"%s\",result=\"ok\"} %" PRIu64 "\n"
                                "auxline_source_resolves_total{source=\"%s\",result=\"failed\"} %" PRIu64 "\n",
                                source, counts.ok, source, counts.failed);
   if(written < 0 || (size_t)written >= sizeof(body) - length) return false;
   length += (size_t)written;
  }
 }
 if(!metrics_write(body, sizeof(body), &length)) return false;
 return reply_literal(response, "text/plain; version=0.0.4; charset=utf-8", body, length);
}
static bool info_reply(infoview info, jsonreply *out) {
 info.git_branch = (strview){gitbranch, sizeof(gitbranch) - 1U};
 info.git_commit = (strview){git_rev, sizeof(git_rev) - 1U};
 info.build_time = (uint64_t)build_ms;
 info.commit_time = (uint64_t)commit_ms;
#if lavalink
 if(!info.v1) return lavalink_info(&info, out);
#endif
 return write_info(&info, out);
}
static bool response_info(Service *service, route_reply *response, strview path, bool v1) {
 infoview info = {.v1 = v1};
 strview filter_views[filter_count] = {};
 size_t enabled = 0;
 if(service->catalog) {
  info.audio_levels = true;
  for(size_t i = 0; i < filter_count; ++i)
   if(service->config->filters & (1U << i)) filter_views[enabled++] = text_from(filter_names[i]);
  info.filters = filter_views;
  info.filter_count = enabled;
 }
 strview source_views[sources_len + 1U];
 if(service->resolver) {
  info.managers = source_views;
  info.manager_count = catalog_names(service->catalog, source_views);
  info.resolver_health = true;
  info.lyrics = service->config->lyrics;
 }
 if(!info_reply(info, &response->body)) {
  json_reply_free(&response->body);
  return response_error(response, 500, "could not serialize server information", path);
 }
 json_ok(response);
 return true;
}
static bool reply_health(Service *service, route_reply *response, strview path) {
 if(!service->resolver) return response_error(response, 503, "source resolver unavailable", path);
 resolver_snapshot snapshot;
 resolver_snapshot_take(service->resolver, &snapshot);
 size_t players = 0, playing = 0;
 size_t decks_active = 0, decks_retiring = 0;
 deck_counts(service, &decks_active, &decks_retiring);
 registry_counts(service->registry, &players, &playing);
 char buffer[1024];
 const int length =
 snprintf(buffer, sizeof(buffer),
          "{\"status\":\"ok\",\"sessions\":%zu,\"players\":%zu,\"playingPlayers\":%zu,"
          "\"voiceEnabled\":true,\"opusBitrate\":%u,"
          "\"playbackWorkers\":{\"active\":%zu,\"retiring\":%zu,\"capacity\":%zu},"
          "\"sourceResolver\":{\"workers\":%zu,\"active\":%zu,\"queued\":%zu,\"queueCapacity\":%zu,"
          "\"accepted\":%" PRIu64 ",\"rejected\":%" PRIu64 ",\"processed\":%" PRIu64 ",\"cancelledBeforeStart\":%" PRIu64 ",\"pendingDispatch\":%zu}}",
          registry_size(service->registry), players, playing, service->config->opus_bitrate, decks_active, decks_retiring, max_players, snapshot.workers, snapshot.active,
          snapshot.queued, snapshot.queue_capacity, snapshot.accepted, snapshot.rejected, snapshot.processed, snapshot.cancelled_early, snapshot.pending_dispatch);
 if(length <= 0 || (size_t)length >= sizeof(buffer)) return false;
 return reply_literal(response, "application/json", buffer, (size_t)length);
}
static bool decode_error(route_reply *response, strview path, codecrc status) {
 json_reply_free(&response->body);
 if(status == codec_invalid) return response_error(response, 400, "invalid encoded track", path);
 return response_error(response, 500, "could not decode track", path);
}
static codecrc append_decoded(jsonreply *reply, strview encoded, bool comma, bool *wrote) {
 DecodedTrack *decoded;
 const codecrc status = track_decode(encoded, &decoded);
 if(status != codec_ok) return status;
 *wrote = *wrote && (!comma || byte(reply, ',')) && json_append_track(reply, decoded_view(decoded), encoded, false, (strview){});
 free(decoded);
 return codec_ok;
}
static bool on_decode_track(const routerequest *request, route_reply *response) {
 char encoded[encoded_limit];
 size_t size;
 if(!route_track(request->query, "encodedTrack", encoded, sizeof(encoded), &size))
  return response_error(response, 400, "missing, ambiguous or invalid encodedTrack", request->path);
 bool wrote = true;
 const codecrc status = append_decoded(&response->body, (strview){encoded, size}, false, &wrote);
 if(status != codec_ok || !wrote) return decode_error(response, request->path, status == codec_ok ? codec_error : status);
 json_ok(response);
 return true;
}
static bool on_decode_tracks(const routerequest *request, route_reply *response) {
 if(!request->body_size) return response_error(response, 400, "expected between 1 and 64 encoded tracks", request->path);
 yyjson_read_err error;
 yyjson_doc *document = yyjson_read_opts((char *)(uintptr_t)request->body, request->body_size, 0, nullptr, &error);
 if(!document) return decode_error(response, request->path, error.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION ? codec_nomem : codec_invalid);
 defer yyjson_doc_free(document);
 yyjson_val *root = yyjson_doc_get_root(document);
 const size_t count = yyjson_arr_size(root);
 if(!yyjson_is_arr(root) || !count || count > 64) return response_error(response, 400, "expected between 1 and 64 encoded tracks", request->path);
 jsonreply *reply = &response->body;
 bool wrote = byte(reply, '[');
 codecrc status = codec_ok;
 yyjson_arr_iter iterator = yyjson_arr_iter_with(root);
 for(size_t i = 0; i < count; ++i) {
  yyjson_val *item = yyjson_arr_iter_next(&iterator);
  const strview encoded = {yyjson_get_str(item), yyjson_get_len(item)};
  status = append_decoded(reply, encoded, i != 0, &wrote);
  if(status != codec_ok) return decode_error(response, request->path, status);
 }
 if(!wrote || !byte(reply, ']')) return decode_error(response, request->path, codec_error);
 json_ok(response);
 return true;
}
static bool parse_session(const char *body, size_t body_size, sesspatch *patch) {
 yyjson_doc *document = yyjson_read(body, body_size, 0);
 if(!document) return false;
 sesspatch parsed = {};
 yyjson_obj_iter iterator;
 defer yyjson_doc_free(document);
 if(!yyjson_obj_iter_init(yyjson_doc_get_root(document), &iterator)) return false;
 yyjson_val *key;
 while((key = yyjson_obj_iter_next(&iterator))) {
  const yyjson_val *value = yyjson_obj_iter_get_val(key);
  if(yyjson_equals_str(key, "resuming")) {
   if(parsed.set_resuming || !yyjson_is_bool(value)) return false;
   parsed.set_resuming = true;
   parsed.resuming = yyjson_get_bool(value);
  } else if(yyjson_equals_str(key, "timeout")) {
   if(parsed.set_timeout || !yyjson_is_uint(value) || yyjson_get_uint(value) > 86400) return false;
   parsed.set_timeout = true;
   parsed.timeout_seconds = (int64_t)yyjson_get_uint(value);
  }
 }
 *patch = parsed;
 return true;
}
static bool on_session_patch(Service *service, const routerequest *request, route_reply *response, strview route, uint64_t now_ms) {
 strview session_id = {};
 if(!route_session(route, &session_id)) return response_error(response, 404, "session not found", request->path);
 sesspatch patch;
 if(!parse_session(request->body, request->body_size, &patch)) return response_error(response, 400, "invalid session settings body", request->path);
 sess_settings settings;
 const registry_rc status = registry_setup(service->registry, session_id, patch, now_ms, &settings);
 if(status == reg_not_found) return response_error(response, 404, "session not found", request->path);
 if(status != registry_ok) return response_error(response, 400, "invalid session settings", request->path);
 json_ok(response);
 return reply_session(settings, &response->body);
}
static bool on_players_get(Service *service, const routerequest *request, route_reply *response, strview session_id, uint64_t now_ms) {
 plr *const *players;
 size_t player_count = 0;
 const registry_rc status = registry_peek_all(service->registry, session_id, now_ms, &players, &player_count);
 if(status == reg_not_found) return response_error(response, 404, "session not found", request->path);
 json_ok(response);
 return reply_players(players, player_count, wall_ms(), &response->body);
}
static bool on_player_get(Service *service, const routerequest *request, route_reply *response, strview session_id, strview guild_id, uint64_t now_ms) {
 const plr *player = registry_peek(service->registry, session_id, guild_id, now_ms);
 if(!player) return response_error(response, 404, "player not found", request->path);
 json_ok(response);
 return reply_player(player, wall_ms(), &response->body);
}
static bool check_position(plrpatch *patch, const plr *current) {
 if(patch->set_track && !patch->track) {
  patch->set_position = false;
  return true;
 }
 if(!patch->set_position) return true;
 const trackref *track = patch->set_track ? patch->track : current != nullptr && current->has_track ? &current->track : nullptr;
 if(!track) {
  if(patch->position_ms) return false;
  patch->set_position = false;
  return true;
 }
 if(((!track->seekable || track->stream) && (patch->position_ms || !patch->set_track)) || patch->position_ms < 0 || (track->length_ms > 0 && patch->position_ms > track->length_ms))
  return false;
 if(track->has_source_range && (track->source_start_ms < 0 || track->source_end_ms <= track->source_start_ms || (track->length_ms > 0 && track->source_end_ms > track->length_ms) ||
                                patch->position_ms < track->source_start_ms || patch->position_ms >= track->source_end_ms))
  return false;
 if(!patch->set_track && current && current->source_range.present &&
    (current->source_range.start_ms < 0 || current->source_range.end_ms <= current->source_range.start_ms ||
     (track->length_ms > 0 && current->source_range.end_ms > track->length_ms) || patch->position_ms < current->source_range.start_ms ||
     patch->position_ms >= current->source_range.end_ms))
  return false;
 return true;
}
static bool on_player_patch(Service *service, const routerequest *request, route_reply *response, strview session_id, strview guild_id, uint64_t now_ms, bool compat) {
 bool no_replace = false;
 if(!route_no_replace(request->query, &no_replace)) return response_error(response, 400, "invalid noReplace query parameter", request->path);
 patchstatus parse_status = patch_invalid;
 ParsedPatch *owned_patch = patch_parse(request->body, request->body_size, &parse_status, compat);
 if(!owned_patch) {
  if(parse_status == patch_unknown) return response_error(response, 501, "player patch operation is not implemented", request->path);
  if(parse_status == patch_nomem) return response_error(response, 500, "could not parse player patch", request->path);
  return response_error(response, 400, "invalid player patch", request->path);
 }
 defer patch_free(owned_patch);
 plrpatch *patch = patch_value(owned_patch);
 if(!filters_enabled(owned_patch, service->config->filters)) return response_error(response, 400, "player patch sets a disabled filter", request->path);
 if(!registry_exists(service->registry, session_id, now_ms)) return response_error(response, 404, "session not found", request->path);
 const bool track_request = track_requested(owned_patch);
 const plr *current = patch->set_position || (no_replace && track_request) ? registry_peek(service->registry, session_id, guild_id, now_ms) : nullptr;
 if(no_replace && track_request && current && current->has_track) keep_track(owned_patch);
 if(id_requested(owned_patch)) return response_error(response, 501, "identifier track resolution is not implemented", request->path);
 if(!check_position(patch, current)) return response_error(response, 400, "position is outside the seekable track range", request->path);
 if(!registry_can_accept(service->registry, session_id, guild_id, now_ms)) return response_error(response, 503, "player capacity is unavailable", request->path);
 const deckstatus deck_check = check_update(service, session_id, guild_id, patch, now_ms);
 if(deck_check != deck_ok) {
  if(deck_check == deck_full || deck_check == deck_stopping) return response_error(response, 503, "playback worker capacity is unavailable", request->path);
  return response_error(response, 500, "could not prepare playback worker", request->path);
 }
 plr *updated = nullptr;
 const registry_rc update_status = registry_set_player(service->registry, session_id, guild_id, patch, now_ms, &updated);
 if(update_status != registry_ok) {
  if(update_status == registry_nomem) return response_error(response, 500, "could not update player", request->path);
  if(update_status == reg_not_found) return response_error(response, 404, "session not found", request->path);
  if(update_status == reg_rejected) return response_error(response, 503, "player update was rejected", request->path);
  return response_error(response, 400, "invalid player patch", request->path);
 }
 json_ok(response);
 const bool serialized = reply_player(updated, wall_ms(), &response->body);
 const plrupdate update = {
 .guild_id = guild_id,
 .position_ms = updated->position_ms,
 .voice_status = updated->voice_status,
 };
 bool snapshot_taken = false;
 const deckstatus deck_status = deck_apply_snap(service, session_id, updated, now_ms, patch->set_position || patch->set_track, &snapshot_taken);
 if(!snapshot_taken) player_free(updated);
 if(deck_status != deck_ok || !serialized) {
  json_reply_free(&response->body);
  if(deck_status == deck_full) return response_error(response, 503, "playback worker capacity reached", request->path);
  return response_error(response, 500, deck_status != deck_ok ? "could not update playback worker" : "could not serialize player state", request->path);
 }
 jsonreply event = {};
 if(reply_player_update(&update, wall_ms(), &event)) {
  send_to_session(service, session_id, event.data, event.size);
  json_reply_free(&event);
 }
 return true;
}
static bool on_player_delete(Service *service, const routerequest *request, route_reply *response, strview session_id, strview guild_id, uint64_t now_ms) {
 const registry_rc status = registry_del_player(service->registry, session_id, guild_id, now_ms);
 if(status == reg_not_found) return response_error(response, 404, "session not found", request->path);
 lyrics_subscribe(service, session_id, guild_id, false, now_ms);
 core_request_stop(service, session_id, guild_id);
 response->status = 204;
 response->content_type = nullptr;
 return true;
}
Service *service_create(const config *config, Registry *registry, StatsCollector *stats, send_fn send, void *send_context) {
 if(strlen(config->password) > 1024) return nullptr;
 Service *service = calloc(1, sizeof(*service));
 if(!service) return nullptr;
 service->id_sessions = calloc(registry_cap, sizeof(*service->id_sessions));
 if(!service->id_sessions) {
  free(service);
  return nullptr;
 }
 service->config = config;
 service->registry = registry;
 service->stats = stats;
 service->send = send;
 service->send_context = send_context;
 atomic_init(&service->events_pending, false);
 return service;
}
void set_wake(Service *service, wake_fn wake, void *wake_context) {
 if(!service) return;
 service->wake = wake;
 service->wake_context = wake_context;
}
bool service_free(Service *service) {
 if(!service) return true;
 if(!destroy_decks(service)) return false;
 lyrics_drop(service);
 clients_free(service);
 free(service);
 return true;
}
bool authorize(const Service *service, strview authorization) {
 const size_t password_size = strlen(service->config->password);
 return authorization.size == password_size && memcmp(authorization.data, service->config->password, password_size) == 0;
}
bool service_http(Service *service, const routerequest *request, route_reply *response) {
 *response = (route_reply){};
 if(!request->method.size || !request->path.size) return false;
 if(request->path.size > 8192) return response_error(response, 414, "request path exceeds the service limit", (strview){"", 0});
 if(request->query.size > 8192 || (request->query.size && !request->query.data)) return response_error(response, 400, "invalid request query", request->path);
 if(request->method.size > 16) return response_error(response, 400, "invalid http method", request->path);
 if(request->authorization.size > 1024) return response_error(response, 431, "authorization header exceeds the service limit", request->path);
 if(request->body_size > 65536) return response_error(response, 413, "request body exceeds the service limit", request->path);
 if(request->body_size && !request->body) return response_error(response, 400, "request body is missing", request->path);
 uint64_t now_ms = 0;
 if(!mono_ms(&now_ms)) return false;
 registry_prune(service->registry, now_ms);
 if(text_is(request->method, "GET") && text_is(request->path, "/metrics")) {
  if(!authorize(service, request->authorization)) return response_error(response, 401, "invalid authorization", request->path);
  return reply_metrics(service, response);
 }
#if lavalink
 if(text_is(request->method, "GET") && text_is(request->path, "/version")) return reply_literal(response, "text/plain; charset=utf-8", appver, sizeof(appver) - 1U);
#endif
 const bool v1 = text_starts(request->path, "/v1/");
 if(!v1 && (!lavalink || !text_starts(request->path, "/v4/"))) return response_error(response, 404, "unknown route", request->path);
 const strview route = {request->path.data + 3U, request->path.size - 3U};
 const bool get = text_is(request->method, "GET");
 if(get) {
  const bool health = text_is(route, v1 ? "/health" : "/auxline/health");
  const bool info = text_is(route, "/info");
  const bool decode = text_is(route, "/decodetrack");
  const bool stats = text_is(route, "/stats");
  if(health || info || decode || stats || text_is(route, "/loadtracks") || (service->lyrics && text_is(route, "/lyrics"))) {
   if(!authorize(service, request->authorization)) return response_error(response, 401, "invalid authorization", request->path);
   if(health) return reply_health(service, response, request->path);
   if(info) return response_info(service, response, request->path, v1);
   if(decode) return on_decode_track(request, response);
   if(stats) return stats_reply(service, response, v1, false);
  }
 } else if(text_is(request->method, "POST") && text_is(route, "/decodetracks")) {
  if(!authorize(service, request->authorization)) return response_error(response, 401, "invalid authorization", request->path);
  return on_decode_tracks(request, response);
 }
 if(text_starts(route, "/sessions/")) {
  strview session_id = {};
  strview guild_id = {};
  static constexpr char lyrics_suffix[] = "/lyrics/subscribe";
  if(service->lyrics && route.size > sizeof(lyrics_suffix) - 1U && !memcmp(route.data + route.size - (sizeof(lyrics_suffix) - 1U), lyrics_suffix, sizeof(lyrics_suffix) - 1U) &&
     route_player((strview){route.data, route.size - (sizeof(lyrics_suffix) - 1U)}, &session_id, &guild_id) &&
     (text_is(request->method, "POST") || text_is(request->method, "DELETE"))) {
   if(!authorize(service, request->authorization)) return response_error(response, 401, "invalid authorization", request->path);
   const unsigned int status = lyrics_subscribe(service, session_id, guild_id, text_is(request->method, "POST"), now_ms);
   if(status == 204) {
    response->status = 204;
    return true;
   }
   return response_error(response, (int)status, status == 404 ? "unknown player" : "unable to subscribe to lyrics", request->path);
  }
  const bool player = route_player(route, &session_id, &guild_id);
  const bool players = get && !player && route_players(route, &session_id);
  const bool patch = text_is(request->method, "PATCH");
  const bool remove = player && text_is(request->method, "DELETE");
  if((get && player) || players || patch || remove) {
   if(!authorize(service, request->authorization)) return response_error(response, 401, "invalid authorization", request->path);
   if(get) return player ? on_player_get(service, request, response, session_id, guild_id, now_ms) : on_players_get(service, request, response, session_id, now_ms);
   if(remove) return on_player_delete(service, request, response, session_id, guild_id, now_ms);
   return player ? on_player_patch(service, request, response, session_id, guild_id, now_ms, !v1) : on_session_patch(service, request, response, route, now_ms);
  }
 }
 if(!v1) {
  if(!authorize(service, request->authorization)) return response_error(response, 401, "invalid authorization", request->path);
  return response_error(response, 501, "this lavalink v4 endpoint or operation is not implemented", request->path);
 }
 return response_error(response, 404, "unknown route", request->path);
}
void http_reply_free(route_reply *response) {
 json_reply_free(&response->body);
 *response = (route_reply){};
}
