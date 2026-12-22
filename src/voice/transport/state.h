// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "clock.h"
#include "voice.h"
#include "dave/context.h"
#include "gateway/control.h"
#include "gateway/creds.h"
#include "gateway/queue.h"
#include "gateway/resolve.h"
#include "crypto.h"
#include "discovery.h"
#include "loop.h"
#include "queue.h"
#include "stutter.h"
#include "cipher.h"
#include "status.h"
#include "udp.h"
#include <openssl/ssl.h>
#include <stdatomic.h>
#include <threads.h>
#include <time.h>
struct voiceconn {
 mtx_t life_mutex;
 cnd_t life_cond;
 mtx_t send_mutex;
 mtx_t queue_mutex;
 mtx_t context_mutex;
 voiceconn *reactor_next;
 int64_t reactor_due_ns;
 size_t reactor_index;
 int reactor_poll_fd;
 bool reactor_event;
 bool reactor_drain;
 atomic_bool started;
 atomic_bool stop_requested;
 atomic_bool connected;
 atomic_bool ready;
 atomic_bool awaiting_dave;
 atomic_int_fast64_t ping_ms;
 bool stop_speaking;
 voicewake *wake_signal;
 voicestore status_store;
 gateway_queue pending_ws;
 framequeue frames;
 seq_tracker gateway_seq;
 heartbeat_watch beatdog;
 handshake_end handshake_by;
 probetimer probetime;
 pingtimer udp_keepalive;
 udp_budget keepalive_budget;
 udp_budget udp_send_budget;
 rtp_nonces nonce_history;
 voiceaead *aead_context;
 reconnect_wait retry_backoff;
 voice_cipher cipher;
 int udp;
 webcurl_loop *context;
 SSL_CTX *tls_context;
 voicedns *resolution;
 ws_client_upgrade *upgrade;
 ws_link *client;
 gateway_message outgoing;
 gateway_control sending_control;
 bool control_valid;
 bool gateway_invalid;
 bool peergone;
 bool gwfatal;
 uint16_t close_code;
 int gateway_fd;
 uint32_t gateway_interest;
 size_t address_cursor;
 dave_ctx *dave;
 gateway_creds credentials;
 uint32_t ssrc;
 uint32_t rtp_timestamp;
 uint16_t rtp_sequence;
 int heartbeat_ms;
 int64_t nextbeat;
 int64_t next_attempt_ns;
 int64_t next_frame_ns;
 int64_t frame_slot_ns;
 int64_t last_packet_ns;
 int64_t rtp_clock_ns;
 int64_t beatnonce;
 uint32_t silence_left;
 voiceretry last_failure;
 voiceretry pending_failure;
 bool reconnecting;
 bool gateway_up;
 bool protocol_selected;
 bool probing;
 bool udp_key_ready;
 bool speaking;
 bool speaking_pending;
 bool speakpending;
 bool speakdirty;
 int64_t lastspeak;
 bool terminal_close;
 bool nonce_unusable;
 bool paused;
 bool sending_frame;
 bool heartbeat_due;
 framestats counts;
 stutter_state stutter;
 int refill_streak;
};
static inline void reset_udp_timing(voiceconn *transport) {
 discovery_reset(&transport->probetime);
 keepalive_reset(&transport->udp_keepalive);
 send_budget_reset(&transport->keepalive_budget);
 send_budget_reset(&transport->udp_send_budget);
}
static inline int64_t monotonic_ns(void) { return (int64_t)mono_now_ns(); }
bool voice_poll_open(voiceconn *transport);
void voice_poll_close(voiceconn *transport);
bool voice_poll_step(voiceconn *transport);
