// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../session/registry.h"
#include "../media/media.h"
#include "voice.h"
#include <stddef.h>
#include <stdint.h>
static constexpr size_t event_cap = 16;
static constexpr size_t guild_cap = 21;
typedef struct Deck Deck;
typedef void (*event_ready_fn)(void *context);
typedef enum deckstatus { deck_ok = 0, deck_invalid, deck_nomem, deck_thread, deck_stopping, deck_unready, deck_full } deckstatus;
typedef enum eventkind { track_start = 0, trackend, track_error, track_stuck, player_update, seek_event, voice_event, deck_stopped, event_overflow, track_replaced } eventkind;
typedef enum endreason { end_finished = 0, end_replaced, end_stopped, end_failed, end_cleanup } endreason;
typedef enum errorseverity { error_common = 0, error_suspicious, error_fault } errorseverity;
typedef enum errordomain { deck_error_none = 0, deck_error_pipe, deck_error_voice, deck_error_deck } errordomain;
typedef enum deckerror { terminal_overflow = 1 } deckerror;
typedef struct decklevels {
 uint64_t track_gen;
 uint64_t voice_gen;
 uint64_t levels_gen;
 metersnap snapshot;
 uint64_t win_start;
 uint64_t win_end;
 int64_t position_ms;
} decklevels;
typedef struct deckevent {
 eventkind kind;
 uint64_t track_gen;
 uint64_t voice_gen;
 uint64_t link_gen;
 int64_t position_ms;
 trackrange source_range;
 union {
  struct {
   voicestatus voice_status;
   int64_t sent_at_ms;
   union {
    uint64_t start_ms;
    uint64_t voice_ms;
   };
   bool playing;
  };
  struct {
   errorseverity fault_severity;
   errordomain error_domain;
   uint32_t error_code;
   char error_detail[256];
  };
  endreason end_reason;
  bool seek_accepted;
 };
} deckevent;
typedef struct deckcfg {
 media_catalog *borrowed_catalog;
 strview bot_user_id;
 unsigned int opus_bitrate;
 unsigned int fade_frames;
 unsigned int seek_ramp_ms;
 unsigned int pause_ramp_ms;
 bool stop_speaking;
 event_ready_fn notify_event_ready;
 void *event_context;
} deckcfg;
deckstatus deck_create(const deckcfg *config, plr *initial_snapshot, Deck **out);
deckstatus deck_apply_update(Deck *deck, plr *snapshot);
bool deck_take_event(Deck *deck, deckevent *event);
void deck_lyrics_next(Deck *deck, uint64_t position_ms);
bool deck_lyrics_pos(Deck *deck, uint64_t generation, int64_t *position_ms);
bool deck_has_levels(const Deck *deck);
bool deck_take_levels(Deck *deck, decklevels *audio_levels);
void deck_request_stop(Deck *deck, bool explicit_stop);
bool deck_voice_closed(const Deck *deck);
bool deck_finished(const Deck *deck);
bool deck_stuck(const Deck *deck);
bool deck_stuck_tick(Deck *deck, uint64_t now_ms);
bool deck_frame_stats(const Deck *deck, uint64_t *sent, uint64_t *nulled);
deckstatus deck_free(Deck *deck);
