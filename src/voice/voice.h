// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../text.h"
#include "../audio.h"
#include <stddef.h>
#include <stdint.h>
typedef struct voice_transport VoiceTransport;
typedef struct voice_wake_signal VoiceWakeSignal;
typedef enum voice_result : uint32_t {
 voice_ok = 0,
 voice_deferred = 1,
 voice_bad_arg = 2,
 voice_bad_creds = 3,
 voice_already_running = 4,
 voice_not_ready = 5,
 voice_congestion = 7,
 voice_shutdown = 8,
 voice_thread_error = 9,
 voice_wrong_thread = 10
} voice_result;
typedef enum voice_error_kind : uint32_t { error_bad_creds = 0, voice_error_link = 2 } voice_error_kind;
typedef enum voice_retry_error : uint32_t {
 reconnect_none = 0,
 retry_gateway_conn = 1,
 retry_handshake_timeout = 2,
 retry_heartbeat_timeout = 3,
 retry_udp_discovery = 4,
 retry_udp_link = 5,
 retry_protocol_error = 6,
 retry_crypto_error = 7,
 retry_dave_error = 8,
 retry_final_close = 9,
 retry_bad_nonce = 10,
 retry_service_error = 11,
 retry_init_error = 12
} voice_retry_error;
typedef struct voice_error {
 voice_error_kind kind;
 const char *detail;
} voice_error;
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
 VoiceWakeSignal *wake_signal;
 bool stop_speaking;
} voice_config;
typedef struct voice_status_snapshot {
 uint64_t generation;
 int64_t ping_ms;
 voice_retry_error last_failure;
 uint16_t close_code;
 bool connected;
 bool ready;
 bool awaiting_dave;
 bool reconnecting;
} voice_status_snapshot;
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
void wake_free(VoiceWakeSignal *signal);
void wake_notify(VoiceWakeSignal *signal);
VoiceTransport *voice_link_create(const voice_config *config, voice_error *error);
voice_result voice_link_connect(VoiceTransport *transport, const voice_creds *credentials, voice_error *error);
voice_result voice_send_frame(VoiceTransport *transport, encoded_frame frame);
void voice_clear_queue(VoiceTransport *transport);
void voice_guard_refill(VoiceTransport *transport, unsigned int duration_ms);
void voice_set_paused(VoiceTransport *transport, bool paused);
voice_result voice_link_free(VoiceTransport *transport);
queuestate voice_link_queue(const VoiceTransport *transport);
framestats voice_frame_counts(VoiceTransport *transport, size_t *buffered, stutterlog *report);
stutterlog voice_stutter_flush(VoiceTransport *transport);
bool voice_has_audio(const VoiceTransport *transport);
bool voice_link_ready(const VoiceTransport *transport);
bool voice_snapshot(const VoiceTransport *transport, voice_status_snapshot *snapshot, uint64_t *revision);
