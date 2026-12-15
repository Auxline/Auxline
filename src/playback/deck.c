// SPDX-License-Identifier: Apache-2.0
#include "deck-state.h"
#include <stddefer.h>
#include "clock.h"
#include "deck-events.h"
#include "deck-filters.h"
#include "deck-frames.h"
#include "deck-media.h"
#include "deck-timeline.h"
#include "deck-update.h"
#include "deck-voice.h"
#include "audio-levels.h"
#include "track.h"
#include "../audio.h"
#include "../voice/transport/wake-signal.h"
#include "timeline.h"
#include <threads.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static_assert(pcm_rate == 48000 && framesamples == 960, "playback requires 48 kHz, 20 ms opus frames");
static_assert(pcm_channels == 2, "playback requires stereo opus frames");
static_assert(frame_ms == 20, "playback requires 20 ms opus frames");
static atomic_uint deck_retained;
static bool deck_step(Deck *deck);
static bool reserve_held_slot(void) {
 unsigned int current = atomic_load_explicit(&deck_retained, memory_order_relaxed);
 for(;;) {
  if(current >= max_players) return false;
  if(atomic_compare_exchange_weak_explicit(&deck_retained, &current, current + 1U, memory_order_acq_rel, memory_order_relaxed)) return true;
 }
}
static void free_held_slot(Deck *deck) {
 if(!deck->slot_counted) return;
 deck->slot_counted = false;
 atomic_fetch_sub_explicit(&deck_retained, 1, memory_order_release);
}
void deck_dog_publish(Deck *deck, bool force, bool resume) {
 const plr *snapshot = deck->current_snapshot;
 const bool active = snapshot != nullptr && snapshot->has_track && snapshot->has_voice && !snapshot->paused && !deck->track_completed && !deck->pipeline_eof &&
                     (!deck->track_started || deck->pipeline_loaded) && !atomic_load_explicit(&deck->stop_requested, memory_order_acquire);
 if(!force && atomic_load_explicit(&deck->watchdog.active, memory_order_acquire) == active) return;
 const uint64_t track_gen = snapshot != nullptr ? snapshot->track_gen : 0;
 const uint64_t voice_gen = snapshot != nullptr ? snapshot->voice_gen : 0;
 mtx_lock(&deck->state_mutex);
 defer mtx_unlock(&deck->state_mutex);
 if(deck->watchdog.suspended && !resume) return;
 watchdog_publish_locked(&deck->watchdog, active, track_gen, voice_gen, &deck->active_range, snapshot != nullptr ? &snapshot->source_range : nullptr, deck_now_ms());
}
static void deck_dog_suspend(Deck *deck) {
 mtx_lock(&deck->state_mutex);
 watchdog_suspend_locked(&deck->watchdog, deck_now_ms());
 mtx_unlock(&deck->state_mutex);
}
bool deck_stuck(const Deck *deck) { return deck_dog_active(&deck->watchdog); }
static bool stuck_blocked(Deck *deck) {
 return atomic_load_explicit(&deck->stop_requested, memory_order_acquire) || atomic_load_explicit(&deck->finished, memory_order_acquire) || deck->watchdog.suspended ||
        deck_has_pending(deck) || !deck_stuck(deck);
}
bool deck_stuck_tick(Deck *deck, uint64_t now_ms) {
 if(!deck_stuck(deck) || atomic_load_explicit(&deck->stop_requested, memory_order_acquire) || atomic_load_explicit(&deck->finished, memory_order_acquire) ||
    mtx_trylock(&deck->transport_mutex) != thrd_success)
  return false;
 defer mtx_unlock(&deck->transport_mutex);
 VoiceTransport *const transport = deck->transport;
 if(!transport || mtx_trylock(&deck->state_mutex) != thrd_success) return false;
 if(stuck_blocked(deck)) {
  mtx_unlock(&deck->state_mutex);
  return false;
 }
 const uint64_t track_gen = deck->watchdog.track_gen;
 const uint64_t voice_gen = deck->watchdog.voice_gen;
 mtx_unlock(&deck->state_mutex);
 voice_status_snapshot status = {.ping_ms = -1};
 const bool status_valid = voice_snapshot(transport, &status, nullptr);
 queuestate buffer = {};
 if(status_valid && status.generation && status.connected && status.ready && !status.awaiting_dave && !status.reconnecting) buffer = voice_link_queue(transport);
 if(mtx_trylock(&deck->state_mutex) != thrd_success) return false;
 defer mtx_unlock(&deck->state_mutex);
 if(stuck_blocked(deck) || deck->watchdog.track_gen != track_gen || deck->watchdog.voice_gen != voice_gen) return false;
 const uint64_t active_voice_gen = atomic_load_explicit(&deck->active_voice_gen, memory_order_acquire);
 deckevent stuck;
 if(!watchdog_check_locked(&deck->watchdog, now_ms, active_voice_gen, voice_gen, status_valid, &status, &buffer, &stuck) || !deck_event_push(deck, &stuck)) return false;
 deck->watchdog.event_emitted = true;
 return true;
}
static void deck_cleanup(Deck *deck) {
 deck_drop_pipe(deck);
 release_identity(deck);
 if(!deck_drop_link(deck, 0)) deck_link_error(deck, "unable to safely destroy the voice transport");
 deck_drop_cancel(deck, &deck->media_cancel);
 mtx_lock(&deck->state_mutex);
 plr *pending = atomic_load_explicit(&deck->pending_snapshot, memory_order_relaxed);
 atomic_store_explicit(&deck->pending_snapshot, nullptr, memory_order_relaxed);
 mtx_unlock(&deck->state_mutex);
 player_free(deck->current_snapshot);
 deck->current_snapshot = nullptr;
 player_free(pending);
}
typedef struct {
 Deck *head;
 Deck *tail;
} deckqueue;
static once_flag deck_workers_once = ONCE_FLAG_INIT;
static mtx_t deck_work_mutex;
static cnd_t deck_has_work;
static deckqueue deck_playing_queue, deck_control_queue;
static bool deck_started;
static unsigned deck_worker_count, deck_work_running, deck_work_queued;
static uint64_t work_pressure_ms;
static int deck_worker(void *context);
static bool deck_worker_start(void) {
 thrd_t worker;
 if(thrd_create(&worker, deck_worker, nullptr) != thrd_success) return false;
 ++deck_worker_count;
 thrd_detach(worker);
 return true;
}
static void deck_finish(Deck *deck) {
 mtx_lock(&deck->state_mutex);
 const bool explicit_stop = deck->explicit_stop;
 mtx_unlock(&deck->state_mutex);
 plr terminal_snapshot = {};
 if(explicit_stop && !deck->track_completed && deck->current_snapshot && deck->current_snapshot->has_track) {
  terminal_snapshot.has_track = true;
  terminal_snapshot.track_gen = deck->current_snapshot->track_gen;
  terminal_snapshot.voice_gen = deck->current_snapshot->voice_gen;
  terminal_snapshot.source_range = deck->current_snapshot->source_range;
 }
 deck_cleanup(deck);
 if(terminal_snapshot.has_track) deck_emit_end(deck, end_stopped, &terminal_snapshot);
 deck_flush_error(deck);
 release_terminal(deck, 0);
 atomic_store_explicit(&deck->stopped_available, true, memory_order_release);
 deck_schedule_ready(deck);
}
static void deck_queue_locked(Deck *deck) {
 deckqueue *queue = deck->work_playing ? &deck_playing_queue : &deck_control_queue;
 deck->work_active = true;
 wake_disarm(deck->wake_signal);
 if(queue->tail) queue->tail->work_next = deck;
 else queue->head = deck;
 queue->tail = deck;
 ++deck_work_queued;
 const unsigned demand = deck_work_queued + deck_work_running;
 if(demand >= deck_worker_count && demand > 1) {
  work_pressure_ms = deck_now_ms();
  if(demand > deck_worker_count && deck_worker_count < 96) (void)deck_worker_start();
 }
 cnd_signal(&deck_has_work);
}
static void deck_worker_wake(VoiceWakeSignal *signal) {
 mtx_lock(&deck_work_mutex);
 Deck *deck = wake_ctx(signal);
 if(deck && !deck->work_active) deck_queue_locked(deck);
 mtx_unlock(&deck_work_mutex);
}
static bool wait_work_locked(void) {
 while(!deck_work_queued) {
  if(deck_worker_count - deck_work_running <= 1) {
   cnd_wait(&deck_has_work, &deck_work_mutex);
   continue;
  }
  const uint64_t now = deck_now_ms();
  const uint64_t idle = now >= work_pressure_ms ? now - work_pressure_ms : 0;
  if(idle >= 5000) return false;
  struct timespec deadline;
  if(timespec_get(&deadline, TIME_UTC) != TIME_UTC) {
   cnd_wait(&deck_has_work, &deck_work_mutex);
   continue;
  }
  const uint64_t remain = 5000UL - idle;
  deadline.tv_sec += (time_t)(remain / 1000U);
  deadline.tv_nsec += (long)(remain % 1000U) * 1'000'000L;
  if(deadline.tv_nsec >= 1'000'000'000) {
   ++deadline.tv_sec;
   deadline.tv_nsec -= 1'000'000'000L;
  }
  cnd_timedwait(&deck_has_work, &deck_work_mutex, &deadline);
 }
 return true;
}
static int deck_worker(void *) {
 unsigned playing_burst = 0;
 for(;;) {
  mtx_lock(&deck_work_mutex);
  if(!wait_work_locked()) {
   --deck_worker_count;
   mtx_unlock(&deck_work_mutex);
   return 0;
  }
  --deck_work_queued;
  ++deck_work_running;
  deckqueue *queue = deck_playing_queue.head != nullptr && (!deck_control_queue.head || playing_burst < 8) ? &deck_playing_queue : &deck_control_queue;
  if(queue == &deck_playing_queue) ++playing_burst;
  else playing_burst = 0;
  Deck *deck = queue->head;
  queue->head = deck->work_next;
  if(!queue->head) queue->tail = nullptr;
  deck->work_next = nullptr;
  mtx_unlock(&deck_work_mutex);
  bool progress = false;
  uint64_t observed = 0;
  for(unsigned budget = 0; budget < 12 && !deck_is_stopping(deck); ++budget) {
   deck_deliver_ready(deck);
   observed = wake_gen(deck->wake_signal);
   plr *snapshot = deck_take_snapshot(deck);
   if(snapshot) {
    deck_dog_suspend(deck);
    deck_process(deck, snapshot);
    deck_dog_publish(deck, true, true);
    deck_flush_error(deck);
    progress = true;
    continue;
   }
   if(deck_has_pending(deck)) {
    progress = true;
    continue;
   }
   progress = deck_step(deck);
   deck_dog_publish(deck, false, false);
   deck_flush_error(deck);
   deck_deliver_ready(deck);
   if(!progress) break;
  }
  const bool done = deck_is_stopping(deck);
  if(done) deck_finish(deck);
  const bool playing = !done && deck->track_started && deck->pipeline_loaded && !deck->pipeline_eof && !deck->track_completed && deck->current_snapshot &&
                       (!deck->current_snapshot->paused || deck->pause_pending) && deck->has_last_voice && deck->last_voice_status.ready;
  mtx_lock(&deck_work_mutex);
  --deck_work_running;
  if(done) {
   wake_unbind(deck->wake_signal);
   atomic_store_explicit(&deck->finished, true, memory_order_release);
   deck_deliver_ready(deck);
  } else {
   deck->work_active = false;
   deck->work_playing = playing;
   if(progress || !wake_arm(deck->wake_signal, observed)) deck_queue_locked(deck);
  }
  mtx_unlock(&deck_work_mutex);
 }
}
static void deck_workers_start(void) {
 mtx_init(&deck_work_mutex, mtx_plain);
 cnd_init(&deck_has_work);
 mtx_lock(&deck_work_mutex);
 deck_started = deck_worker_start();
 mtx_unlock(&deck_work_mutex);
}
static void deck_destroy(Deck *deck) {
 wake_free(deck->wake_signal);
 cnd_destroy(&deck->event_space_condition);
 mtx_destroy(&deck->event_mutex);
 mtx_destroy(&deck->transport_mutex);
 mtx_destroy(&deck->state_mutex);
 free_held_slot(deck);
 free(deck);
}
deckstatus deck_create(const deckcfg *config, plr *initial_snapshot, Deck **out) {
 *out = nullptr;
 if(!config->borrowed_catalog || !deck_text_valid(config->bot_user_id, guild_cap - 1U) || !deck_text_valid(initial_snapshot->guild_id, guild_cap - 1U)) return deck_invalid;
 call_once(&deck_workers_once, deck_workers_start);
 if(!deck_started) return deck_thread;
 Deck *deck = calloc(1, sizeof(*deck));
 if(!deck) return deck_nomem;
 memcpy(deck->bot_user_id, config->bot_user_id.data, config->bot_user_id.size);
 memcpy(deck->guild_id, initial_snapshot->guild_id.data, initial_snapshot->guild_id.size);
 mtx_init(&deck->state_mutex, mtx_plain);
 mtx_init(&deck->transport_mutex, mtx_plain);
 mtx_init(&deck->event_mutex, mtx_plain);
 cnd_init(&deck->event_space_condition);
 deck->wake_signal = wake_create(deck_worker_wake, deck);
 if(!deck->wake_signal) {
  deck_destroy(deck);
  return deck_nomem;
 }
 deck->catalog = config->borrowed_catalog;
 deck->opus_bitrate = config->opus_bitrate;
 deck->fade_frames = config->fade_frames;
 deck->seek_ramp_ms = config->seek_ramp_ms;
 deck->pause_ramp_ms = config->pause_ramp_ms;
 deck->stop_speaking = config->stop_speaking;
 deck->ready_notice = config->notify_event_ready;
 deck->event_context = config->event_context;
 deck->bot_id_size = config->bot_user_id.size;
 deck->guild_id_size = initial_snapshot->guild_id.size;
 atomic_init(&deck->pending_snapshot, initial_snapshot);
 atomic_init(&deck->stop_requested, false);
 atomic_init(&deck->finished, false);
 atomic_init(&deck->ready_pending, false);
 atomic_init(&deck->stopped_available, false);
 atomic_init(&deck->lyrics_next_ms, UINT64_MAX);
 atomic_init(&deck->levels_ready, false);
 atomic_init(&deck->stats_sent, 0);
 atomic_init(&deck->stats_nulled, 0);
 atomic_init(&deck->stats_valid, false);
 atomic_init(&deck->event_gen, 0);
 atomic_init(&deck->event_revision, 0);
 atomic_init(&deck->event_track, false);
 atomic_init(&deck->active_voice_gen, 0);
 deck_watchdog_init(&deck->watchdog);
 if(!reserve_held_slot()) {
  deck_destroy(deck);
  return deck_full;
 }
 deck->slot_counted = true;
 mtx_lock(&deck_work_mutex);
 deck_queue_locked(deck);
 mtx_unlock(&deck_work_mutex);
 *out = deck;
 return deck_ok;
}
void deck_request_stop(Deck *deck, bool explicit_stop) {
 if(!deck) return;
 mtx_lock(&deck->state_mutex);
 deck->explicit_stop = deck->explicit_stop || explicit_stop;
 atomic_store_explicit(&deck->stop_requested, true, memory_order_release);
 deck_cancel_locked(deck);
 mtx_unlock(&deck->state_mutex);
 mtx_lock(&deck->event_mutex);
 cnd_broadcast(&deck->event_space_condition);
 mtx_unlock(&deck->event_mutex);
 deck_notify(deck);
}
bool deck_voice_closed(const Deck *deck) { return atomic_load_explicit(&deck->active_voice_gen, memory_order_acquire) == 0; }
bool deck_finished(const Deck *deck) { return atomic_load_explicit(&deck->finished, memory_order_acquire); }
deckstatus deck_free(Deck *deck) {
 mtx_lock(&deck_work_mutex);
 mtx_unlock(&deck_work_mutex);
 if(!deck_drop_link(deck, 0)) return deck_thread;
 if(deck->terminal_pending) return deck_unready;
 mtx_lock(&deck->event_mutex);
 const bool has_events =
 queue_pending(&deck->event_queue) || atomic_load_explicit(&deck->levels_ready, memory_order_relaxed) || atomic_load_explicit(&deck->stopped_available, memory_order_acquire);
 mtx_unlock(&deck->event_mutex);
 if(has_events) return deck_unready;
 deck_destroy(deck);
 return deck_ok;
}
static bool fail_track(Deck *deck) {
 deck_fail_pipe(deck);
 return true;
}
static bool deck_step(Deck *deck) {
 if(!deck->current_snapshot || deck_is_stopping(deck)) return false;
 bool ready = false;
 if(deck->current_snapshot->has_voice) {
  if(!deck->transport) {
   if(deck->ws_fail_gen == deck->current_snapshot->voice_gen) return false;
   deck_new_link(deck, deck->current_snapshot);
   return true;
  }
  ready = deck_update_voice(deck);
 } else if(deck->transport) {
  if(!deck_drop_link(deck, 0)) deck_link_error(deck, "unable to safely destroy the inactive voice transport");
 }
 if(deck->pause_pending && (!ready || !deck->pipeline_loaded || deck->track_completed || !deck->current_snapshot->has_track)) {
  deck->pause_pending = false;
  if(deck->pipeline) pipeline_pause_ramp(deck->pipeline, 0, false);
  voice_set_paused(deck->transport, true);
  return true;
 }
 if(deck->current_snapshot->paused || !ready) deck->start_since = 0;
 if(!deck->current_snapshot->has_track || deck->track_completed || (deck->current_snapshot->paused && !deck->pause_pending) || !ready) return false;
 if(!deck->track_started && !deck->start_since && !deck->current_snapshot->paused) deck->start_since = deck_now_ms();
 VoiceTransport *measured_link;
 size_t buffered;
 if(deck_frame_outcome(deck, &measured_link, &buffered)) return true;
 const bool seek_faded = deck->seek_pending && (!deck->pipeline_loaded || deck->pipeline_eof || pipeline_seek_faded(deck->pipeline));
 if(seek_faded || (deck->pause_pending && (!deck->pipeline_loaded || deck->pipeline_eof || pipeline_pause_faded(deck->pipeline)))) {
  if(deck->has_pending_frame) return deck_send_pending(deck);
  if(deck->frame_pos_count || voice_has_audio(deck->transport)) return false;
  if(seek_faded) {
   deck_commit_seek(deck);
  } else {
   deck->pause_pending = false;
   voice_set_paused(deck->transport, true);
   if(deck->pipeline_eof) return deck_finish_pipe(deck);
   if(deck_emit_update(deck, false, wall_ms())) deck->last_report_ms = 0;
  }
  return true;
 }
 if(deck->pipeline_eof) return deck_finish_pipe(deck);
 if(!deck->pipeline_loaded) {
  if(deck_load_track(deck) || deck_is_stopping(deck) || deck_has_pending(deck)) return true;
  if(deck->media_cancel && !deck_renew_cancel(deck, &deck->media_cancel)) deck_emit_error(deck, nullptr, "unable to refresh the media cancellation token");
  return fail_track(deck);
 }
 const size_t buffered_frames = measured_link != nullptr && deck->transport == measured_link ? buffered : voice_link_queue(deck->transport).buffered;
 if(buffered_frames >= 8) return false;
 if(deck->has_pending_frame) return deck_send_pending(deck);
 if(!deck->media_cancel) {
  deck->media_cancel = deck_new_cancel(deck);
  if(!deck->media_cancel) {
   deck_emit_error(deck, nullptr, "unable to create a media cancellation token");
   return fail_track(deck);
  }
 }
 media_frame_view frame;
 media_error_view error;
 const media_result status = pipeline_next_frame(deck->pipeline, &frame, &error);
 if(status == result_cancelled) {
  if(!deck_is_stopping(deck) && deck->current_snapshot->track.seekable && !deck->current_snapshot->track.stream) {
   deck->recover_pos_ms = resume_pos(deck);
   deck->recovery_active = true;
  }
  deck_close_audio(deck);
  deck_drop_cancel(deck, &deck->media_cancel);
  return true;
 }
 if(status != result_ok) {
  deck_emit_error(deck, &error, "the pipeline failed while producing an audio frame");
  return fail_track(deck);
 }
 if(!frame.data && !frame.size) {
  deck->pipeline_eof = true;
  return true;
 }
 if(!frame.size) {
  deck_emit_error(deck, nullptr, "the pipeline returned an invalid opus frame");
  return fail_track(deck);
 }
 const int64_t frame_position_ms = (int64_t)(frame.sample_pos / (pcm_rate / 1000U));
 if(frame_position_ms < deck->last_frame_ms || !deck_in_range(deck, frame_position_ms)) {
  deck_emit_error(deck, nullptr, "the pipeline returned a non-monotonic or out-of-range frame");
  return fail_track(deck);
 }
 int64_t eff_end_time = 0;
 const bool has_eff_end = resolve_end_time(deck->current_snapshot->end_time_ms, deck->active_range.present, deck->active_range.end_ms, &eff_end_time);
 deck->last_frame_ms = frame_position_ms;
 dog_note_frame(deck, deck_now_ms());
 deck->pending_frame = frame;
 pending_frame_set(deck, true);
 deck->pending_end_ms = advance_position(frame_position_ms, (int64_t)frame_ms, has_eff_end, eff_end_time);
 if(deck->current_snapshot->audio_levels) {
  const metersnap *levels = pipeline_take_levels(deck->pipeline);
  if(levels) deck_stage_levels(deck, levels);
 }
 return deck_send_pending(deck);
}
