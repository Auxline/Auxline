// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../text.h"
#include "../audio.h"
#include <stddef.h>
#include <stdint.h>
typedef struct voiceconn voiceconn;
typedef struct voicewake voicewake;
typedef enum voice_result : uint32_t { voice_ok = 0, voice_bad_creds = 3, voice_not_ready = 5, voice_congestion = 7, voice_shutdown = 8, voice_thread_error = 9 } voice_result;
typedef enum voiceretry : uint32_t {
 reconnect_none = 0,
 badconn = 1,
 shaketimeout = 2,
 beattimeout = 3,
 badprobe = 4,
 retry_udp_link = 5,
 badproto = 6,
 badcrypto = 7,
 retry_dave_error = 8,
 finalclose = 9,
 retry_bad_nonce = 10,
 badservice = 11,
 retry_init_error = 12
} voiceretry;
typedef struct voice_creds {
 strview bot_user_id;
 strview guild_id;
 strview token;
 strview endpoint;
 strview discord_session;
 strview channel_id;
} voice_creds;
typedef struct encoded_frame {
 const uint8_t *opus;
 size_t opus_length;
 int64_t position_ms;
 bool observe;
} encoded_frame;
typedef struct voice_config {
 voicewake *wake_signal;
 bool stop_speaking;
} voice_config;
typedef struct voicesnap {
 uint64_t generation;
 int64_t ping_ms;
 voiceretry last_failure;
 uint16_t close_code;
 bool connected;
 bool ready;
 bool awaiting_dave;
 bool reconnecting;
} voicesnap;
typedef struct queuestate {
 size_t buffered;
 bool ready;
} queuestate;
typedef struct stutterlog {
 int64_t position_ms, end_ms, max_ms;
 uint64_t count;
} stutterlog;
typedef struct framestats {
 int64_t first_media_ns;
 uint64_t admitted;
 uint64_t local_sent;
 uint64_t clocked_no_key;
 uint64_t send_failed;
 uint64_t discarded;
} framestats;
typedef struct packettotals {
 uint64_t sent;
 uint64_t lost;
} packettotals;
packettotals voice_packet_totals(void);
void wake_free(voicewake *signal);
void wake_notify(voicewake *signal, bool now);
voiceconn *voice_link_create(const voice_config *config);
voice_result voice_link_connect(voiceconn *transport, const voice_creds *credentials);
voice_result voice_send_frame(voiceconn *transport, encoded_frame frame);
void voice_clear_queue(voiceconn *transport);
void voice_guard_refill(voiceconn *transport, unsigned int duration_ms);
void voice_set_paused(voiceconn *transport, bool paused);
void voice_link_free(voiceconn *transport);
queuestate voice_link_queue(voiceconn *transport);
framestats voice_frame_counts(voiceconn *transport, size_t *buffered, stutterlog *report);
stutterlog voice_stutter_flush(voiceconn *transport);
bool voice_has_audio(voiceconn *transport);
bool voice_link_ready(const voiceconn *transport);
bool voice_snapshot(voiceconn *transport, voicesnap *snapshot, uint64_t *revision);
