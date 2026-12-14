// SPDX-License-Identifier: Apache-2.0
#include "clock.h"
#include "deck-state.h"
#include "metrics.h"
#include "log/log.h"
#include "voice/gateway/close-policy.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
void deck_send_reply(Service *service, strview session_id, jsonreply *response) {
 if(response->data && response->size) deliver_event(service, session_id, &response->data, response->size);
 json_reply_free(response);
}
static void push_update(Service *service, const struct ServiceDeck *entry, const plr *player) {
 const strview session_id = {entry->session_id, session_id_len};
 if(!player || !session_up(service, session_id)) return;
 const double rate = player->paused || !player->playing                ? 0.0
                     : (player->filters.present & (1U << time_filter)) ? (double)player->filters.timescale.speed * (double)player->filters.timescale.rate
                                                                       : 1.0;
 const plrupdate update = {
 .guild_id = player->guild_id,
 .position_ms = player->position_ms,
 .sent_at_ms = entry->sent_at_ms,
 .rate = rate,
 .voice_status = player->voice_status,
 };
 jsonreply response = {};
 if(reply_player_update(&update, wall_ms(), &response)) deck_send_reply(service, session_id, &response);
}
static void send_update(Service *service, const struct ServiceDeck *entry, uint64_t now_ms) {
 const strview session_id = {entry->session_id, session_id_len}, guild_id = {entry->guild_id, entry->guild_id_size};
 push_update(service, entry, registry_peek(service->registry, session_id, guild_id, now_ms));
}
strview end_reason_of(endreason reason) {
 switch(reason) {
 case end_finished: return (strview){"finished", sizeof("finished") - 1U};
 case end_replaced: return (strview){"replaced", sizeof("replaced") - 1U};
 case end_stopped: return (strview){"stopped", sizeof("stopped") - 1U};
 case end_failed: return (strview){"loadFailed", sizeof("loadFailed") - 1U};
 case end_cleanup: return (strview){"cleanup", sizeof("cleanup") - 1U};
 }
 return (strview){"cleanup", sizeof("cleanup") - 1U};
}
static strview error_severity(errorseverity severity) {
 switch(severity) {
 case error_common: return (strview){"common", sizeof("common") - 1U};
 case error_suspicious: return (strview){"suspicious", sizeof("suspicious") - 1U};
 case error_fault: return (strview){"fault", sizeof("fault") - 1U};
 }
 return (strview){"common", sizeof("common") - 1U};
}
static const char *voice_error_of(uint32_t failure) {
 switch(failure) {
 case retry_gateway_conn: return "gateway connection";
 case retry_handshake_timeout: return "handshake timeout";
 case retry_heartbeat_timeout: return "heartbeat timeout";
 case retry_udp_discovery: return "udp discovery";
 case retry_udp_link: return "udp transport";
 case retry_protocol_error: return "protocol error";
 case retry_crypto_error: return "encryption error";
 case retry_dave_error: return "dave failure";
 case retry_bad_nonce: return "nonce exhausted";
 case retry_service_error: return "service failure";
 case retry_init_error: return "initialization failure";
 default: return nullptr;
 }
}
static void deck_log_track(loglevel level, const char *action, strview guild_id, strview encoded, strview detail, int64_t ms) {
 if(!log_enabled(level)) return;
 DecodedTrack *decoded = nullptr;
 const trackref *track = track_decode(encoded, &decoded) == codec_ok ? decoded_view(decoded) : nullptr;
 const strview title = track ? track->title : text_from("unknown track");
 if(!detail.data) detail = track ? track->source_name : text_from("unknown");
 log_line(level, "player", "%s · %.*s · %.*s%s%.*s%s%s", action, (int)guild_id.size, guild_id.data, (int)title.size, title.data, detail.size ? " · " : "", (int)detail.size,
          detail.data, ms ? " · " : "", ms ? log_ms(ms).text : "");
 free(decoded);
}
static bool deck_on_event(Service *service, struct ServiceDeck *entry, const deckevent *event, uint64_t now_ms, bool deliver_events) {
 const strview session_id = {entry->session_id, session_id_len}, guild_id = {entry->guild_id, entry->guild_id_size};
 track_hist *history = event->kind != voice_event && event->kind != deck_stopped && event->kind != track_replaced ? history_find(entry, event->track_gen) : nullptr;
 jsonreply response = {};
 switch(event->kind) {
 case track_replaced: history_remove(entry, event->track_gen); return true;
 case track_start:
  if(!history) return true;
  registry_started(service->registry, session_id, guild_id, history->snapshot.encoded_track, event->track_gen, event->source_range, now_ms);
  history->snapshot.position_ms = event->position_ms;
  entry->sent_at_ms = event->sent_at_ms;
  if(history->snapshot.src_rev > entry->played_rev) {
   entry->played_rev = history->snapshot.src_rev;
   metric_play(history->source);
   if(history->play_ms && now_ms >= history->play_ms) metric_time(metric_first_audio, now_ms - history->play_ms);
  }
  const bool slow = event->start_ms >= 2000;
  deck_log_track(slow ? log_warn : log_info, slow ? "slow start" : "started", guild_id, history->snapshot.encoded_track, (strview){}, slow ? (int64_t)event->start_ms : 0);
  if(deliver_events && track_start_event(guild_id, history->snapshot.track_gen, history->snapshot.encoded_track, event->position_ms, history->snapshot.user_data_json, &response))
   deck_send_reply(service, session_id, &response);
  return true;
 case trackend:
  if(!history) return true;
  if(event->end_reason == end_finished && registry_newer_seek(service->registry, session_id, guild_id, history->snapshot.src_rev, history->snapshot.seek_generation, now_ms)) {
   history_remove(entry, event->track_gen);
   return true;
  }
  clear_finished(service->registry, session_id, guild_id, history->snapshot.encoded_track, event->track_gen, now_ms);
  history->snapshot.position_ms = event->position_ms;
  metric_end(event->end_reason);
  const strview end = end_reason_of(event->end_reason);
  deck_log_track(log_info, "ended", guild_id, history->snapshot.encoded_track,
                 event->end_reason == end_finished ? text_from("")
                 : event->end_reason == end_failed ? text_from("load failed")
                                                   : end,
                 0);
  if(deliver_events &&
     reply_track_end(guild_id, history->snapshot.track_gen, history->snapshot.encoded_track, end, event->position_ms, history->snapshot.user_data_json, &response))
   deck_send_reply(service, session_id, &response);
  history_remove(entry, event->track_gen);
  if(event->end_reason == end_finished && deliver_events) entry->advance_pending = true;
  return true;
 case track_stuck:
  if(!history) return true;
  history->snapshot.position_ms = event->position_ms;
  deck_log_track(log_warn, "stuck", guild_id, history->snapshot.encoded_track, text_from("no audio for 10s"), 0);
  if(deliver_events &&
     track_stuck_event(guild_id, history->snapshot.track_gen, history->snapshot.encoded_track, event->position_ms, 10000, history->snapshot.user_data_json, &response)) {
   registry_stuck(service->registry, session_id, guild_id, history->snapshot.encoded_track, event->track_gen, event->source_range, event->position_ms, now_ms);
   deck_send_reply(service, session_id, &response);
   send_update(service, entry, now_ms);
  }
  return true;
 case player_update: {
  if(history) {
   history->snapshot.position_ms = event->position_ms;
   entry->sent_at_ms = event->sent_at_ms;
  }
  const regupdate update = {
  .encoded = history != nullptr ? history->snapshot.encoded_track : (strview){},
  .track_gen = event->track_gen,
  .source_range = event->source_range,
  .position_ms = event->position_ms,
  .playing = event->playing,
  .voice_gen = event->voice_gen,
  .voice_status = event->voice_status,
  };
  const plr *player = registry_apply(service->registry, session_id, guild_id, &update, now_ms);
  if(deliver_events) push_update(service, entry, player);
  return true;
 }
 case seek_event:
  if(history && history->seek_ms && history->snapshot.seek_generation > entry->measured_seek) {
   if(event->seek_accepted && now_ms >= history->seek_ms) metric_time(metric_seek, now_ms - history->seek_ms);
   entry->measured_seek = history->snapshot.seek_generation;
  }
  if(history) {
   history->snapshot.position_ms = event->position_ms;
   registry_set_position(service->registry, session_id, guild_id, history->snapshot.encoded_track, event->track_gen, event->position_ms, now_ms);
  }
  if(deliver_events) send_update(service, entry, now_ms);
  return true;
 case voice_event:
  if(event->voice_status.ready && !entry->voice_ready) {
   if(!entry->voice_lost)
    log_line(log_debug, "voice", "ready · %.*s%s%s", (int)guild_id.size, guild_id.data, event->voice_status.ping_ms >= 0 ? " · " : "",
             event->voice_status.ping_ms >= 0 ? log_ms(event->voice_status.ping_ms).text : "");
   else if(entry->voice_lost_ms && event->voice_ms >= entry->voice_lost_ms)
    log_line(log_info, "voice", "resumed · %.*s · %s", (int)guild_id.size, guild_id.data, log_ms((int64_t)(event->voice_ms - entry->voice_lost_ms)).text);
   else log_line(log_info, "voice", "resumed · %.*s", (int)guild_id.size, guild_id.data);
   entry->voice_lost = false;
  } else if(!event->voice_status.connected && entry->voice_ready) {
   metric_drop();
   const uint16_t code = event->voice_status.close_code;
   if(code)
    log_line(log_warn, "voice", "disconnected · %.*s · %u %s · %s", (int)guild_id.size, guild_id.data, (unsigned)code, voice_close_reason(code),
             close_stops_retry(code) ? "waiting for bot" : "reconnecting");
   else {
    const char *reason = voice_error_of(event->voice_status.failure);
    log_line(log_warn, "voice", "disconnected · %.*s%s%s", (int)guild_id.size, guild_id.data, reason ? " · " : "", reason ? reason : "");
   }
   entry->voice_lost = true;
   entry->voice_lost_ms = event->voice_ms;
  }
  entry->voice_ready = event->voice_status.ready;
  registry_set_voice(service->registry, session_id, guild_id, event->voice_gen, &event->voice_status, now_ms);
  if(deliver_events) send_update(service, entry, now_ms);
  return true;
 case track_error:
 case event_overflow: {
  const bool overflow = event->kind == event_overflow;
  if(history) {
   track_end *snapshot = &history->snapshot;
   if(overflow && event->position_ms >= 0) snapshot->position_ms = event->position_ms;
   if(!history->error_emitted) {
    history->error_emitted = true;
    if(!overflow) {
     metric_fault(event->error_domain, event->error_code);
     snapshot->position_ms = event->position_ms;
    }
    registry_claim_end_error(service->registry, session_id, guild_id, event->track_gen, now_ms);
    const strview detail = overflow && !deliver_events ? (strview){} : (strview){event->error_detail, strnlen(event->error_detail, sizeof(event->error_detail))};
    if(!overflow) deck_log_track(log_error, "failed", guild_id, snapshot->encoded_track, detail.size ? detail : (strview){}, 0);
    if(deliver_events) {
     const char *domain = overflow || event->error_domain == deck_error_deck ? "Worker"
                          : event->error_domain == deck_error_pipe           ? "pipe"
                            : event->error_domain == deck_error_voice        ? "voice"
                                                                             : "Playback";
     char cause[96];
     snprintf(cause, sizeof(cause), "%s error code %u", domain, event->error_code);
     const strview message = detail.size ? detail : text_from(overflow ? "playback worker lost terminal events" : "playback failed");
     if(track_error_event(guild_id, snapshot->track_gen, snapshot->encoded_track, snapshot->position_ms, message, error_severity(overflow ? error_fault : event->fault_severity),
                          text_from(cause), snapshot->user_data_json, &response))
      deck_send_reply(service, session_id, &response);
    }
   }
  }
  if(!overflow) return true;
  entry->terminal_overflow_hit = true;
  entry->deliver_overrun = entry->deliver_overrun || deliver_events;
  entry->stop_requested = true;
  entry->deliver_stops = false;
  deck_drop_pending(entry);
  deck_request_stop(entry->deck, false);
  return false;
 }
 case deck_stopped: return true;
 }
 return true;
}
static void handle_levels(Service *service, struct ServiceDeck *entry, const decklevels *audio_levels, uint64_t now_ms, bool deliver_events) {
 if(!deliver_events) return;
 const strview session_id = {entry->session_id, session_id_len}, guild_id = {entry->guild_id, entry->guild_id_size};
 if(!session_up(service, session_id)) return;
 const plr *player = registry_peek(service->registry, session_id, guild_id, now_ms);
 const bool current = player != nullptr && player->has_track && player->has_voice && player->audio_levels && player->track_gen == audio_levels->track_gen &&
                      player->voice_gen == audio_levels->voice_gen && player->levels_gen == audio_levels->levels_gen;
 if(!current) return;
 const bool new_stream = entry->levels_track != audio_levels->track_gen || entry->levels_voice != audio_levels->voice_gen || entry->levels_version != audio_levels->levels_gen;
 const uint64_t prev_window_end = new_stream ? 0 : entry->levels_end;
 if(audio_levels->win_start < prev_window_end) return;
 jsonreply response = {};
 if(reply_levels(&audio_levels->snapshot, guild_id, audio_levels->position_ms, &response)) {
  entry->levels_track = audio_levels->track_gen;
  entry->levels_voice = audio_levels->voice_gen;
  entry->levels_version = audio_levels->levels_gen;
  entry->levels_end = audio_levels->win_end;
  deck_send_reply(service, session_id, &response);
 }
}
void deck_drain(Service *service, struct ServiceDeck *entry, uint64_t now_ms, bool deliver_events) {
 deckevent event;
 while(deck_take_event(entry->deck, &event))
  if(!deck_on_event(service, entry, &event, now_ms, deliver_events)) return;
 decklevels audio_levels;
 while(deck_has_levels(entry->deck) && deck_take_levels(entry->deck, &audio_levels)) handle_levels(service, entry, &audio_levels, now_ms, deliver_events);
}
