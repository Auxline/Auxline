// SPDX-License-Identifier: Apache-2.0
#include "grow.h"
#include "text-pack.h"
#include "../protocol/track-codec.h"
#include "deck-state.h"
#include "metrics.h"
#include "log/log.h"
#include "service-state.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
static deckstatus retry_update(Service *service, struct ServiceDeck *entry, uint64_t now_ms);
static deckstatus apply_pending(Service *service, struct ServiceDeck *entry, uint64_t now_ms);
void core_frame_stats(const Service *service, statssnap *snapshot) {
 snapshot->has_frame_stats = false;
 int64_t counted = 0;
 int64_t sent_total = 0;
 int64_t nulled_total = 0;
 int64_t deficit_total = 0;
 for(size_t index = 0; index < service->deck_count; ++index) {
  uint64_t sent = 0;
  uint64_t nulled = 0;
  if(!deck_frame_stats(service->decks[index].deck, &sent, &nulled) || sent > 3000U * 2U || nulled > 3000U * 2U) continue;
  sent_total += (int64_t)sent;
  nulled_total += (int64_t)nulled;
  deficit_total += INT64_C(3000) - (int64_t)(sent + nulled);
  ++counted;
 }
 if(!counted) return;
 snapshot->has_frame_stats = true;
 snapshot->frames_sent = sent_total / counted;
 snapshot->frames_nulled = nulled_total / counted;
 snapshot->frames_deficit = deficit_total / counted;
}
void deck_counts(const Service *service, size_t *active, size_t *retiring) {
 *active = 0;
 *retiring = 0;
 for(size_t index = 0; index < service->deck_count; ++index) {
  const struct ServiceDeck *entry = &service->decks[index];
  if(entry->stop_requested || (entry->deck && deck_finished(entry->deck))) ++*retiring;
  else ++*active;
 }
}
static void deck_free_storage(Service *service) {
 if(service->decks) (void)munmap(service->decks, service->deck_capacity * sizeof(*service->decks));
 service->decks = nullptr;
 service->deck_capacity = 0;
}
static bool resize_decks(Service *service, size_t capacity) {
 const size_t bytes = capacity * sizeof(*service->decks);
 struct ServiceDeck *decks = service->decks ? mremap(service->decks, service->deck_capacity * sizeof(*service->decks), bytes, MREMAP_MAYMOVE)
                                            : mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
 if(decks == MAP_FAILED) return false;
 service->decks = decks;
 service->deck_capacity = capacity;
 return true;
}
static bool deck_reserve(Service *service) {
 return service->deck_count < service->deck_capacity || resize_decks(service, grow_count(service->deck_capacity, service->deck_count + 1U, 4, max_players));
}
static void deck_shrink(Service *service) {
 size_t capacity = service->deck_capacity;
 while(capacity > 4 && service->deck_count <= capacity / 4U) capacity /= 2;
 if(capacity != service->deck_capacity) (void)resize_decks(service, capacity);
}
struct ServiceDeck *deck_find(Service *service, strview session_id, strview guild_id) {
 const uint64_t session_hash = reg_session_hash(session_id);
 for(size_t index = 0; index < service->deck_count; ++index) {
  struct ServiceDeck *entry = &service->decks[index];
  if(entry->session_hash == session_hash && entry->guild_id_size == guild_id.size && !memcmp(entry->session_id, session_id.data, session_id.size) &&
     !memcmp(entry->guild_id, guild_id.data, guild_id.size))
   return entry;
 }
 return nullptr;
}
static bool track_snapshot(const plr *player, track_end *out) {
 *out = (track_end){
 .src_rev = player->src_rev,
 .seek_generation = player->seek_generation,
 .position_ms = player->position_ms,
 .track_gen = player->track_gen,
 .encoded_track = player->encoded_track,
 .user_data_json = player->user_data_json,
 };
 if(!out->encoded_track.size) return false;
 strview *fields[] = {&out->encoded_track, &out->user_data_json};
 char *storage;
 return pack_text(&storage, fields, _Countof(fields), false, false);
}
static void history_free(struct ServiceDeck *entry) {
 free(entry->track_history);
 entry->track_history = nullptr;
 entry->history_cap = 0;
}
track_hist *history_find(struct ServiceDeck *entry, uint64_t generation) {
 for(size_t index = 0; index < entry->history_count; ++index)
  if(entry->track_history[index].snapshot.track_gen == generation) return &entry->track_history[index];
 return nullptr;
}
static deckstatus history_record(struct ServiceDeck *entry, const plr *player, bool *created) {
 track_hist *history = history_find(entry, player->track_gen);
 *created = !history;
 if(!history && entry->history_count >= event_cap) return deck_full;
 track_end snapshot;
 if(!track_snapshot(player, &snapshot)) return deck_nomem;
 if(!history) {
  if(entry->history_count == entry->history_cap) {
   track_hist *entries = grow_array(entry->track_history, &entry->history_cap, entry->history_count + 1U, 1, event_cap, sizeof(*entries));
   if(!entries) {
    end_snapshot_free(&snapshot);
    return deck_nomem;
   }
   entry->track_history = entries;
  }
  entry->track_history[entry->history_count++] =
  (track_hist){.snapshot = snapshot, .play_ms = player->play_ms, .seek_ms = player->seek_ms, .source = metric_source(player->track.source_name)};
 } else {
  end_snapshot_free(&history->snapshot);
  history->snapshot = snapshot;
 }
 return deck_ok;
}
deckstatus check_update(Service *service, strview session_id, strview guild_id, const plrpatch *patch, uint64_t now_ms) {
 if(atomic_load_explicit(&service->events_pending, memory_order_acquire)) deck_tick(service, now_ms);
 const plr *current = registry_peek(service->registry, session_id, guild_id, now_ms);
 struct ServiceDeck *entry = deck_find(service, session_id, guild_id);
 const bool has_track_now = current != nullptr && current->has_track;
 const bool will_have_track = patch->set_track ? patch->track != nullptr : has_track_now;
 if(entry) {
  if(entry->stop_requested) return deck_stopping;
  if(!will_have_track || entry->history_count < event_cap) return deck_ok;
  if(patch->set_track || (has_track_now && (patch->set_position || patch->set_voice || !history_find(entry, current->track_gen)))) return deck_full;
  return deck_ok;
 }
 const bool will_have_voice = patch->set_voice ? patch->voice != nullptr : current != nullptr && current->has_voice;
 if(!will_have_track && !will_have_voice) return deck_ok;
 if(service->deck_count >= max_players) return deck_full;
 return deck_reserve(service) ? deck_ok : deck_nomem;
}
void history_remove(struct ServiceDeck *entry, uint64_t generation) {
 track_hist *history = history_find(entry, generation);
 if(!history) return;
 end_snapshot_free(&history->snapshot);
 memmove(history, history + 1, (--entry->history_count - (size_t)(history - entry->track_history)) * sizeof(*history));
 if(!entry->history_count) history_free(entry);
}
static void deck_event_ready(void *context) {
 Service *service = context;
 const bool was_pending = atomic_exchange_explicit(&service->events_pending, true, memory_order_acq_rel);
 if(!was_pending && service->wake) service->wake(service->wake_context);
}
void deck_drop_pending(struct ServiceDeck *entry) {
 if(!entry->pending.player) return;
 const uint64_t generation = entry->pending.player->track_gen;
 const bool remove_history = entry->pending.history_ready && entry->pending.new_history;
 player_free(entry->pending.player);
 entry->pending = (struct pending_update){};
 if(remove_history) history_remove(entry, generation);
}
static bool keeps_update(deckstatus status) { return status == deck_ok || status == deck_full || status == deck_nomem; }
static void remove_deck(Service *service, size_t index) {
 struct ServiceDeck *entry = &service->decks[index];
 player_free(entry->pending.player);
 for(size_t i = 0; i < entry->history_count; ++i) end_snapshot_free(&entry->track_history[i].snapshot);
 free(entry->track_history);
 const size_t last = --service->deck_count;
 if(index != last) service->decks[index] = service->decks[last];
}
deckstatus deck_apply_snap(Service *service, strview session_id, plr *snapshot, uint64_t now_ms, bool pos_explicit, bool *snapshot_taken) {
 *snapshot_taken = false;
 if(!session_id_valid(session_id.data, session_id.size) || !discord_id_valid(snapshot->guild_id)) return deck_invalid;
 struct ServiceDeck *entry = deck_find(service, session_id, snapshot->guild_id);
 const bool added = !entry;
 if(!added) {
  if(entry->stop_requested) return deck_stopping;
  deck_drop_pending(entry);
 }
 if((added || !entry->deck) && !snapshot->has_track && !snapshot->has_voice) return deck_ok;
 if(added) {
  if(service->deck_count == max_players) return deck_full;
  if(!deck_reserve(service)) return deck_nomem;
  entry = &service->decks[service->deck_count++];
  *entry = (struct ServiceDeck){.guild_id_size = snapshot->guild_id.size, .session_hash = reg_session_hash(session_id)};
  memcpy(entry->session_id, session_id.data, session_id.size);
  memcpy(entry->guild_id, snapshot->guild_id.data, snapshot->guild_id.size);
 }
 entry->pending = (struct pending_update){.player = snapshot, .explicit_pos = !added && pos_explicit};
 const bool starting = !entry->deck;
 const deckstatus status = starting ? retry_update(service, entry, now_ms) : apply_pending(service, entry, now_ms);
 if(keeps_update(status)) {
  *snapshot_taken = true;
  return deck_ok;
 }
 if(starting) {
  *snapshot_taken = true;
  deck_drop_pending(entry);
  if(added) remove_deck(service, service->deck_count - 1U);
 } else {
  if(entry->pending.new_history) history_remove(entry, snapshot->track_gen);
  entry->pending = (struct pending_update){};
 }
 return status;
}
static deckstatus start_deck(Service *service, struct ServiceDeck *entry, uint64_t now_ms) {
 const strview session_id = {entry->session_id, session_id_len};
 const strview bot_user_id = registry_user_id(service->registry, session_id, now_ms);
 if(!bot_user_id.data) return deck_invalid;
 const deckcfg config = {
 .borrowed_catalog = service->catalog,
 .bot_user_id = bot_user_id,
 .opus_bitrate = service->config->opus_bitrate,
 .fade_frames = (service->config->filter_ramp_ms + frame_ms - 1U) / frame_ms,
 .seek_ramp_ms = service->config->seek_ramp_ms,
 .pause_ramp_ms = service->config->pause_ramp_ms,
 .stop_speaking = true,
 .notify_event_ready = deck_event_ready,
 .event_context = service,
 };
 Deck *deck = nullptr;
 const deckstatus status = deck_create(&config, entry->pending.player, &deck);
 if(status == deck_ok) {
  entry->deck = deck;
  entry->pending = (struct pending_update){};
 }
 return status;
}
static deckstatus retry_update(Service *service, struct ServiceDeck *entry, uint64_t now_ms) {
 plr *pending = entry->pending.player;
 if(!pending) return deck_ok;
 const strview session_id = {entry->session_id, session_id_len};
 const strview guild_id = {entry->guild_id, entry->guild_id_size};
 const plr *current = entry->stop_requested ? nullptr : registry_peek(service->registry, session_id, guild_id, now_ms);
 if(!current || current->has_track != pending->has_track || current->track_gen != pending->track_gen || current->has_voice != pending->has_voice ||
    current->voice_gen != pending->voice_gen || current->audio_levels != pending->audio_levels || current->levels_gen != pending->levels_gen) {
  deck_drop_pending(entry);
  return deck_stopping;
 }
 if(!entry->pending.explicit_pos) pending->position_ms = current->position_ms;
 return apply_pending(service, entry, now_ms);
}
static deckstatus apply_pending(Service *service, struct ServiceDeck *entry, uint64_t now_ms) {
 if(!entry->pending.history_ready) {
  if(entry->pending.player->has_track) {
   bool history_new;
   const deckstatus status = history_record(entry, entry->pending.player, &history_new);
   if(status != deck_ok) return status;
   entry->pending.new_history = history_new;
  }
  entry->pending.history_ready = true;
 }
 if(!entry->deck) return entry->pending.player->has_voice ? start_deck(service, entry, now_ms) : deck_ok;
 const deckstatus status = deck_apply_update(entry->deck, entry->pending.player);
 if(status == deck_ok) entry->pending = (struct pending_update){};
 return status;
}
static void request_entry_stop(struct ServiceDeck *entry, bool deliver_stops) {
 deck_drop_pending(entry);
 entry->deliver_stops = deliver_stops;
 if(entry->stop_requested) return;
 entry->stop_requested = true;
 deck_request_stop(entry->deck, deliver_stops);
}
void core_request_stop(Service *service, strview session_id, strview guild_id) {
 struct ServiceDeck *entry = deck_find(service, session_id, guild_id);
 if(entry) request_entry_stop(entry, true);
}
void stop_session(Service *service, strview session_id) {
 if(session_id.size != session_id_len) return;
 for(size_t index = 0; index < service->deck_count; ++index)
  if(!memcmp(service->decks[index].session_id, session_id.data, session_id.size)) request_entry_stop(&service->decks[index], false);
}
static void deck_advance(Service *service, struct ServiceDeck *entry, uint64_t now_ms) {
 entry->advance_pending = false;
 if(entry->stop_requested) return;
 char session[session_id_len], guild[guild_cap];
 const strview session_id = {session, session_id_len}, guild_id = {guild, entry->guild_id_size};
 memcpy(session, entry->session_id, session_id.size);
 memcpy(guild, entry->guild_id, guild_id.size);
 const plr *current = registry_peek(service->registry, session_id, guild_id, now_ms);
 if(!current || current->has_track || !current->next_encoded.size) return;
 DecodedTrack *decoded = nullptr;
 if(track_decode(current->next_encoded, &decoded) == codec_ok) {
  const plrpatch patch = {
  .set_track = true,
  .track = decoded_view(decoded),
  .encoded_track = current->next_encoded,
  .set_next_track = true,
  };
  plr *updated = nullptr;
  if(check_update(service, session_id, guild_id, &patch, now_ms) == deck_ok &&
     registry_set_player(service->registry, session_id, guild_id, &patch, now_ms, &updated) == registry_ok) {
   bool transferred = false;
   deck_apply_snap(service, session_id, updated, now_ms, true, &transferred);
   if(!transferred) player_free(updated);
  }
 }
 free(decoded);
}
void deck_tick(Service *service, uint64_t now_ms) {
 const size_t previous_count = service->deck_count;
 const bool check_watchdog = now_ms >= service->next_dog_ms;
 if(check_watchdog) service->next_dog_ms = now_ms + UINT64_C(100);
 atomic_exchange_explicit(&service->events_pending, false, memory_order_acq_rel);
 size_t index = 0;
 while(index < service->deck_count) {
  struct ServiceDeck *entry = &service->decks[index];
  const strview session_id = {entry->session_id, session_id_len};
  if(!entry->deck) {
   if(entry->stop_requested || !registry_has_hashed(service->registry, session_id, entry->session_hash, now_ms) || !keeps_update(retry_update(service, entry, now_ms))) {
    deck_drop_pending(entry);
    entry->stop_requested = true;
   }
   if(!entry->deck) {
    if(entry->stop_requested || !entry->pending.player) remove_deck(service, index);
    else ++index;
    continue;
   }
  }
  if(!entry->stop_requested && !registry_has_hashed(service->registry, session_id, entry->session_hash, now_ms)) request_entry_stop(entry, false);
  else if(!entry->stop_requested && deck_finished(entry->deck)) {
   entry->stop_requested = true;
   entry->deliver_stops = true;
   deck_drop_pending(entry);
  }
  const bool deliver_events = !entry->stop_requested || entry->deliver_stops;
  if(check_watchdog && !entry->stop_requested && !entry->pending.player && deck_stuck(entry->deck)) (void)deck_stuck_tick(entry->deck, now_ms);
  deck_drain(service, entry, now_ms, deliver_events);
  if(!keeps_update(retry_update(service, entry, now_ms))) request_entry_stop(entry, false);
  if(!entry->stop_requested || !deck_finished(entry->deck) || deck_free(entry->deck) != deck_ok) {
   ++index;
   continue;
  }
  if(entry->terminal_overflow_hit) {
   const strview guild_id = {entry->guild_id, entry->guild_id_size};
   for(size_t history_index = 0; history_index < entry->history_count; ++history_index) {
    track_hist *history = &entry->track_history[history_index];
    clear_finished(service->registry, session_id, guild_id, history->snapshot.encoded_track, history->snapshot.track_gen, now_ms);
    if(entry->deliver_overrun) {
     jsonreply response = {};
     if(reply_track_end(guild_id, history->snapshot.track_gen, history->snapshot.encoded_track, end_reason_of(end_cleanup), history->snapshot.position_ms,
                        history->snapshot.user_data_json, &response))
      deck_send_reply(service, session_id, &response);
    }
   }
  }
  remove_deck(service, index);
 }
 for(size_t advance = 0; advance < service->deck_count; ++advance)
  if(service->decks[advance].advance_pending) deck_advance(service, &service->decks[advance], now_ms);
 if(!service->deck_count && service->decks) deck_free_storage(service);
 else if(service->deck_count < previous_count) deck_shrink(service);
}
static void deck_sleep(void) {
 const struct timespec delay = {.tv_sec = 0, .tv_nsec = 1'000'000};
 nanosleep(&delay, nullptr);
}
bool destroy_decks(Service *service) {
 uint64_t start = 0;
 if(service->deck_count && !mono_ms(&start)) return false;
 const uint64_t shutdown_by_ms = start > UINT64_MAX - 5000 ? UINT64_MAX : start + 5000;
 for(size_t index = 0; index < service->deck_count; ++index) {
  struct ServiceDeck *entry = &service->decks[index];
  deck_drop_pending(entry);
  entry->stop_requested = true;
  if(!entry->deck) continue;
  entry->deliver_stops = false;
  deck_request_stop(entry->deck, false);
 }
 while(service->deck_count) {
  struct ServiceDeck *entry = &service->decks[0];
  if(!entry->deck) {
   remove_deck(service, 0);
   continue;
  }
  while(!deck_finished(entry->deck)) {
   uint64_t now_ms = 0;
   if(!mono_ms(&now_ms) || now_ms >= shutdown_by_ms) return false;
   deck_drain(service, entry, now_ms, false);
   deck_sleep();
  }
  deckstatus destroy_status = deck_unready;
  for(unsigned int attempt = 0; attempt < 128; ++attempt) {
   uint64_t now_ms = 0;
   if(!mono_ms(&now_ms) || now_ms >= shutdown_by_ms) break;
   deck_drain(service, entry, now_ms, false);
   destroy_status = deck_free(entry->deck);
   if(destroy_status == deck_ok) break;
   if(destroy_status != deck_unready && destroy_status != deck_thread) break;
   deck_sleep();
  }
  if(destroy_status != deck_ok) return false;
  remove_deck(service, 0);
 }
 atomic_store_explicit(&service->events_pending, false, memory_order_release);
 deck_free_storage(service);
 service->wake = nullptr;
 service->wake_context = nullptr;
 return true;
}
