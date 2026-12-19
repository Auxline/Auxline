// SPDX-License-Identifier: Apache-2.0
#include "deck-voice.h"
#include "audio-levels.h"
#include "deck-events.h"
#include "deck-frames.h"
#include "deck-timeline.h"
bool deck_drop_link(Deck *deck, uint64_t voice_gen) {
 mtx_lock(&deck->transport_mutex);
 if(deck->transport) {
  deck_stutter_flush(deck);
  reset_link_queue(deck);
  const voice_result result = voice_link_free(deck->transport);
  if(result != voice_ok) {
   mtx_unlock(&deck->transport_mutex);
   return false;
  }
  deck->transport = nullptr;
 }
 mtx_unlock(&deck->transport_mutex);
 mtx_lock(&deck->state_mutex);
 dog_reset_locked(&deck->watchdog);
 mtx_unlock(&deck->state_mutex);
 deck->link_gen = 0;
 deck->has_last_voice = false;
 pending_frame_set(deck, false);
 deck->frame_pos_head = 0;
 deck->frame_pos_count = 0;
 deck->has_outcome = false;
 deck->stale_frames = 0;
 deck->levels_queued = deck->levels_sent;
 deck_drop_levels(deck);
 levels_reset(deck);
 atomic_store_explicit(&deck->active_voice_gen, voice_gen, memory_order_release);
 return true;
}
void deck_link_error(Deck *deck, const char *detail) {
 if(!deck->teardown_reported) {
  deck_emit_error(deck, nullptr, detail);
  deck->teardown_reported = true;
 }
 atomic_store_explicit(&deck->stop_requested, true, memory_order_release);
 deck_notify(deck);
}
void deck_new_link(Deck *deck, const plr *snapshot) {
 const voice_config config = {.wake_signal = deck->wake_signal, .stop_speaking = true};
 voice_error error = {error_bad_creds, nullptr};
 VoiceTransport *transport = voice_link_create(&config, &error);
 if(!transport) {
  emit_link_error(deck, &error, "unable to create the voice transport");
  return;
 }
 mtx_lock(&deck->transport_mutex);
 deck->transport = transport;
 mtx_unlock(&deck->transport_mutex);
 const voicestate *voice = &snapshot->voice->view;
 const voice_creds credentials = {
 .bot_user_id = {deck->bot_user_id, deck->bot_id_size},
 .guild_id = snapshot->guild_id,
 .token = voice->token,
 .endpoint = voice->endpoint,
 .discord_session = voice->session_id,
 .channel_id = voice->channel_id,
 };
 const voice_result result = voice_link_connect(transport, &credentials, &error);
 if(result != voice_ok) {
  emit_link_error(deck, &error, "unable to connect the voice transport");
  if(!deck_drop_link(deck, snapshot->voice_gen)) deck_link_error(deck, "unable to safely destroy the failed voice transport");
  return;
 }
 voice_set_paused(transport, snapshot->paused);
 deck->waiting_voice = true;
 deck_reset_frames(deck);
 deck_notify(deck);
}
bool deck_update_voice(Deck *deck) {
 voice_status_snapshot snapshot;
 uint64_t revision = deck->has_last_voice ? deck->voice_revision : 0;
 if(!voice_snapshot(deck->transport, &snapshot, &revision)) return deck->has_last_voice && deck->last_voice_status.ready;
 if(!snapshot.generation) return false;
 if(deck->link_gen != snapshot.generation) {
  const bool reconnected = deck->link_gen != 0;
  if(reconnected) deck->start_since = 0;
  if(reconnected && deck->track_started) dog_note_frame(deck, deck_now_ms());
  deck->link_gen = snapshot.generation;
  if(reconnected && deck->pipeline_loaded) {
   if(!deck_recover(deck)) return false;
  } else {
   reset_link_queue(deck);
  }
 }
 const uint64_t active_voice_gen = atomic_load_explicit(&deck->active_voice_gen, memory_order_acquire);
 if(active_voice_gen != deck->current_snapshot->voice_gen) return false;
 const voicestatus status = {
 .connected = snapshot.connected,
 .ready = snapshot.ready,
 .awaiting_dave = snapshot.awaiting_dave,
 .ping_ms = snapshot.ping_ms,
 .close_code = snapshot.close_code,
 .failure = snapshot.last_failure,
 };
 const bool changed = !deck->has_last_voice || status.connected != deck->last_voice_status.connected || status.ready != deck->last_voice_status.ready ||
                      status.awaiting_dave != deck->last_voice_status.awaiting_dave || status.ping_ms != deck->last_voice_status.ping_ms;
 if(!changed || deck_emit_voice(deck, status)) {
  if(changed) {
   deck->last_voice_status = status;
   deck->has_last_voice = true;
  }
  deck->voice_revision = revision;
 }
 if(status.ready && deck->waiting_voice && deck->track_started) dog_note_frame(deck, deck_now_ms());
 deck->waiting_voice = !status.ready;
 return status.ready;
}
