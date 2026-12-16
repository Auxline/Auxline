// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "clock.h"
#include "deck.h"
#include "event-queue.h"
#include "watchdog.h"
#include "../audio.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <threads.h>
#include <time.h>
struct Deck {
 Deck *work_next;
 bool work_active;
 bool work_playing;
 mtx_t state_mutex;
 mtx_t transport_mutex;
 mtx_t event_mutex;
 cnd_t event_space_condition;
 bool slot_counted;
 atomic_bool stop_requested;
 atomic_bool finished;
 atomic_bool ready_pending;
 atomic_bool stopped_available;
 atomic_uint_fast64_t stats_sent;
 atomic_uint_fast64_t stats_nulled;
 atomic_bool stats_valid;
 uint64_t minute_start_ms;
 uint64_t frame_minute_sent;
 uint64_t minute_nulled;
 bool minute_cut;
 atomic_uint_fast64_t event_gen;
 atomic_uint_fast64_t event_revision;
 atomic_bool event_track;
 bool events_resetting;
 deckevent terminal_error;
 bool terminal_pending;
 media_catalog *catalog;
 media_play_id *playback_identity;
 int64_t recover_pos_ms;
 char bot_user_id[guild_cap];
 size_t bot_id_size;
 char guild_id[guild_cap];
 size_t guild_id_size;
 unsigned int opus_bitrate;
 unsigned int fade_frames;
 unsigned int seek_ramp_ms;
 unsigned int pause_ramp_ms;
 bool stop_speaking;
 event_ready_fn ready_notice;
 void *event_context;
 _Atomic(plr *) pending_snapshot;
 bool pending_supersedes;
 plr *current_snapshot;
 cancel_token *active_cancel;
 cancel_token *media_cancel;
 media_pipeline *pipeline;
 VoiceTransport *transport;
 VoiceWakeSignal *wake_signal;
 uint64_t ws_fail_gen;
 bool teardown_reported;
 deck_queue event_queue;
 thrd_t consumer_thread;
 bool consumer_bound;
 atomic_uint_fast64_t lyrics_next_ms;
 atomic_bool levels_ready;
 decklevels audio_levels;
 metersnap meter_result;
 uint64_t levels_sent;
 uint64_t levels_queued;
 uint64_t levels_start;
 uint64_t meter_end;
 bool meter_ready;
 size_t stale_frames;
 uint64_t active_track_gen;
 atomic_uint_fast64_t active_voice_gen;
 uint64_t active_levels_gen;
 uint64_t link_gen;
 uint64_t voice_revision;
 bool has_last_voice;
 voicestatus last_voice_status;
 bool pipeline_loaded;
 bool pipeline_eof;
 bool track_completed;
 bool track_started;
 bool explicit_stop;
 bool has_pending_frame;
 media_frame_view pending_frame;
 int64_t pending_end_ms;
 int64_t last_frame_ms;
 int64_t frame_ends[8];
 size_t frame_pos_head;
 size_t frame_pos_count;
 uint64_t voice_wait_start, start_since;
 deckwatch watchdog;
 int64_t last_sent_ms;
 int64_t seek_pos_ms;
 bool seek_pending;
 bool pause_pending;
 int64_t cur_pos_ms;
 trackrange active_range;
 bool range_pinned;
 uint64_t last_report_ms;
 framestats last_frames;
 bool has_outcome;
};
static inline bool deck_text_valid(strview text, size_t maximum) { return text.size > 0 && text.size <= maximum; }
static inline void dog_start_track(Deck *deck, bool started) {
 deck->track_started = started;
 atomic_store_explicit(&deck->watchdog.track_started, started, memory_order_release);
}
static inline uint64_t deck_now_ms(void) {
 uint64_t now;
 return mono_ms(&now) ? now : 0;
}
static inline void dog_note_frame(Deck *deck, uint64_t progress_ms) { atomic_store_explicit(&deck->watchdog.frame_pos_ms, progress_ms, memory_order_release); }
static inline void watchdog_set_position(Deck *deck, int64_t position_ms) {
 deck->last_sent_ms = position_ms;
 atomic_store_explicit(&deck->watchdog.position_ms, position_ms > 0 ? (uint64_t)position_ms : 0, memory_order_release);
}
static inline void deck_record_position(Deck *deck, int64_t position_ms) {
 watchdog_set_position(deck, position_ms);
 deck->cur_pos_ms = position_ms;
 if(deck->current_snapshot) deck->current_snapshot->position_ms = position_ms;
}
static inline void pending_frame_set(Deck *deck, bool pending) {
 deck->has_pending_frame = pending;
 atomic_store_explicit(&deck->watchdog.pending_frame, pending, memory_order_release);
}
static inline trackrange deck_source_range(const Deck *deck) {
 if(deck->active_range.present) return deck->active_range;
 return deck->current_snapshot ? deck->current_snapshot->source_range : (trackrange){};
}
static inline bool deck_has_pending(const Deck *deck) { return atomic_load_explicit(&deck->pending_snapshot, memory_order_relaxed) != nullptr; }
static inline bool deck_is_stopping(const Deck *deck) { return !deck || atomic_load_explicit(&deck->stop_requested, memory_order_acquire); }
void reset_link_queue(Deck *deck);
void deck_dog_publish(Deck *deck, bool force, bool resume);
void deck_schedule_ready(Deck *deck);
void deck_lyrics_step(Deck *deck);
