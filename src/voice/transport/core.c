// SPDX-License-Identifier: Apache-2.0
#include "clock.h"
#include "voice.h"
#include "../dave/context.h"
#include "../gateway/control.h"
#include "gateway/creds.h"
#include "../gateway/queue.h"
#include "crypto.h"
#include "discovery.h"
#include "link.h"
#include "messages.h"
#include "queue.h"
#include "cipher.h"
#include "send.h"
#include "status.h"
#include "state.h"
#include "udp.h"
#include "../timing.h"
#include <threads.h>
#include <unistd.h>
#include "loop.h"
#include <stdatomic.h>
#include <inttypes.h>
#include <stdio.h>
#include <openssl/rand.h>
void voice_link_notify(voiceconn *transport) { wake_notify(transport->wake_signal); }
void voice_publish(voiceconn *transport) {
 pushvoice(&transport->status_store, atomic_load_explicit(&transport->connected, memory_order_acquire), atomic_load_explicit(&transport->ready, memory_order_acquire),
           atomic_load_explicit(&transport->awaiting_dave, memory_order_acquire), atomic_load_explicit(&transport->ping_ms, memory_order_acquire), transport->reconnecting,
           transport->last_failure, transport->close_code);
 voice_link_notify(transport);
}
static void set_connected(voiceconn *transport, bool connected) {
 atomic_store_explicit(&transport->connected, connected, memory_order_release);
 voice_publish(transport);
}
static void set_ready(voiceconn *transport, bool ready) {
 const bool previous = atomic_exchange_explicit(&transport->ready, ready, memory_order_acq_rel);
 if(ready) {
  backoff_reset(&transport->retry_backoff);
  transport->reconnecting = false;
  transport->last_failure = reconnect_none;
  transport->pending_failure = reconnect_none;
 }
 if(previous != ready || ready) voice_publish(transport);
}
void wake_serve(voiceconn *transport) {
 mtx_lock(&transport->context_mutex);
 if(transport->context) (void)webcurl_loop_wake(transport->context);
 mtx_unlock(&transport->context_mutex);
}
static void close_udp(voiceconn *transport) {
 close(transport->udp);
 transport->udp = voice_bad_udp;
 aead_free(transport->aead_context);
 transport->aead_context = nullptr;
 nonces_disable(&transport->nonce_history);
 transport->cipher = voice_cipher_none;
 transport->udp_key_ready = false;
 transport->protocol_selected = false;
 transport->probing = false;
 transport->ssrc = 0;
 reset_udp_timing(transport);
 atomic_store_explicit(&transport->ping_ms, -1, memory_order_release);
}
void reset_gateway(voiceconn *transport) {
 queue_clear_gw(&transport->pending_ws);
 seq_reset(&transport->gateway_seq);
 heartbeat_reset(&transport->beatdog);
 handshake_reset(&transport->handshake_by);
 transport->speaking = false;
 transport->speaking_pending = false;
 transport->speakpending = false;
 transport->speakdirty = false;
 transport->lastspeak = 0;
 transport->heartbeat_due = false;
 transport->beatnonce = 0;
 transport->heartbeat_ms = 0;
 transport->nextbeat = 0;
 transport->last_packet_ns = 0;
 transport->rtp_clock_ns = 0;
 transport->silence_left = 0;
 transport->pending_failure = reconnect_none;
 atomic_store_explicit(&transport->awaiting_dave, false, memory_order_release);
}
void reset_conn(voiceconn *transport) {
 close_udp(transport);
 transport->gateway_up = false;
 set_ready(transport, false);
 set_connected(transport, false);
 dave_ctx_free(transport->dave);
 transport->dave = nullptr;
 mtx_lock(&transport->send_mutex);
 mtx_lock(&transport->queue_mutex);
 stutter_reset(&transport->stutter);
 transport->counts.first_media_ns = 0;
 transport->counts.discarded += frameq_clear(&transport->frames);
 transport->sending_frame = false;
 transport->next_frame_ns = 0;
 transport->frame_slot_ns = 0;
 mtx_unlock(&transport->queue_mutex);
 mtx_unlock(&transport->send_mutex);
 reset_gateway(transport);
}
void voice_retry(voiceconn *transport, voiceretry failure) {
 transport->last_failure = failure;
 transport->pending_failure = reconnect_none;
 if(transport->terminal_close || transport->nonce_unusable) {
  transport->reconnecting = false;
  voice_publish(transport);
  return;
 }
 const uint32_t ceiling = retry_delay_s(&transport->retry_backoff);
 const uint32_t span = ceiling / 4U + 1U;
 uint32_t jitter;
 RAND_bytes((uint8_t *)&jitter, sizeof(jitter));
 const uint32_t delay_seconds = ceiling - jitter % span;
 transport->next_attempt_ns = monotonic_ns() + (int64_t)delay_seconds * INT64_C(1'000'000'000);
 transport->reconnecting = true;
 voice_publish(transport);
}
void request_retry(voiceconn *transport, voiceretry failure) {
 if(transport->terminal_close || transport->peergone || (transport->nonce_unusable && failure != retry_bad_nonce)) return;
 if(transport->pending_failure == reconnect_none) {
  transport->pending_failure = failure;
  transport->last_failure = failure;
 }
 transport->reconnecting = true;
 transport->gateway_up = false;
 set_ready(transport, false);
 set_connected(transport, false);
 transport->gateway_invalid = true;
 if(!transport->client && !transport->upgrade && !transport->resolution) voice_retry(transport, transport->pending_failure);
 else voice_publish(transport);
}
bool queue_speaking(voiceconn *transport, bool speaking, gateway_control control) {
 char payload[64];
 const int length = snprintf(payload, sizeof(payload), "{\"op\":5,\"d\":{\"speaking\":%d,\"delay\":0,\"ssrc\":%" PRIu32 "}}", speaking, transport->ssrc);
 return queue_payload(transport, payload, length, control);
}
void refresh_speaking(voiceconn *transport) {
 if(!transport->speakdirty || transport->speakpending || !transport->speaking || transport->silence_left || transport->speaking_pending ||
    !atomic_load_explicit(&transport->ready, memory_order_acquire) || !dave_send_ready(transport->dave))
  return;
 const int64_t refresh_deadline = transport->lastspeak + INT64_C(100'000'000);
 if(monotonic_ns() < refresh_deadline) return;
 if(!queue_speaking(transport, true, speaking_refresh)) return;
 transport->speakpending = true;
 transport->speakdirty = false;
}
void send_heartbeat(voiceconn *transport) {
 if(!transport->gateway_up || transport->heartbeat_ms <= 0) return;
 if(transport->heartbeat_due || !heartbeat_ok(&transport->beatdog)) {
  request_retry(transport, beattimeout);
  return;
 }
 const int64_t nonce = heartbeat_nonce(&transport->beatdog, wall_ms());
 char payload[88];
 const int length = snprintf(payload, sizeof(payload), "{\"op\":3,\"d\":{\"t\":%" PRId64 ",\"seq_ack\":%d}}", nonce, sequence_ack(&transport->gateway_seq));
 if(queue_payload(transport, payload, length, control_heartbeat)) {
  transport->heartbeat_due = true;
  transport->beatnonce = nonce;
  transport->nextbeat = monotonic_ns() + (int64_t)transport->heartbeat_ms * INT64_C(1'000'000);
 }
}
static void queue_select_udp(voiceconn *transport, const discovered_addr *address) {
 char payload[160];
 const int length = snprintf(payload, sizeof(payload), "{\"op\":1,\"d\":{\"protocol\":\"udp\",\"data\":{\"address\":\"%s\",\"port\":%u,\"mode\":\"%s\"}}}", address->ip,
                             (unsigned)address->port, cipher_mode(transport->cipher));
 if(queue_payload(transport, payload, length, control_none)) transport->protocol_selected = true;
}
void voice_sync_ready(voiceconn *transport) {
 const bool link_ready = transport->gateway_up && transport->heartbeat_ms > 0 && transport->udp != voice_bad_udp && transport->udp_key_ready;
 const bool media_ready = link_ready && transport->dave && dave_send_ready(transport->dave);
 const bool group_pending = link_ready && transport->dave && dave_awaiting_group(transport->dave);
 if(link_ready && !media_ready && !group_pending) {
  request_retry(transport, retry_dave_error);
  return;
 }
 atomic_store_explicit(&transport->awaiting_dave, group_pending, memory_order_release);
 if(link_ready && !group_pending) handshake_reset(&transport->handshake_by);
 if(link_ready) transport->close_code = 0;
 set_ready(transport, link_ready);
 set_connected(transport, link_ready);
}
bool voice_start_udp(voiceconn *transport, const char *host, size_t host_length, int port) {
 close_udp(transport);
 transport->udp = udp_connect_ipv4(host, host_length, port);
 return transport->udp != voice_bad_udp;
}
static void serve_discovery(voiceconn *transport, int64_t now_ns) {
 if(discovery_late(&transport->probetime, now_ns)) {
  request_retry(transport, badprobe);
  return;
 }
 uint8_t response[discovery_size + 1U];
 for(;;) {
  size_t received = 0;
  const udp_recv_result result = udp_recv_datagram(transport->udp, response, sizeof(response), &received);
  if(result == recv_would_block) break;
  if(result == recv_fatal_error) {
   request_retry(transport, badprobe);
   break;
  }
  discovered_addr address = {};
  if(parse_discovery(response, received, transport->ssrc, &address)) {
   transport->probing = false;
   discovery_reset(&transport->probetime);
   keepalive_start(&transport->udp_keepalive, now_ns);
   queue_select_udp(transport, &address);
   return;
  }
 }
 if(!udp_probe_due(&transport->probetime, now_ns)) return;
 uint8_t request[discovery_size];
 make_discovery(transport->ssrc, request);
 const udp_send_result sent = udp_send_datagram(transport->udp, request, sizeof(request));
 if(sent == send_fatal_error) request_retry(transport, badprobe);
}
static void serve_keepalive(voiceconn *transport, int64_t now_ns) {
 uint8_t packet[keepalive_size];
 if(!next_keepalive(&transport->udp_keepalive, now_ns, packet)) return;
 const udp_send_result result = udp_send_datagram(transport->udp, packet, sizeof(packet));
 if(send_budget_retry(&transport->keepalive_budget, result)) request_retry(transport, retry_udp_link);
}
static bool heartbeat_late(const heartbeat_watch *watchdog, int heartbeat_ms, int64_t now_ns) {
 return watchdog->count >= 2 && now_ns - watchdog->pending[0].sent_at_ns >= (int64_t)heartbeat_ms * INT64_C(2'000'000);
}
static void service_heartbeat(voiceconn *transport, int64_t now_ns) {
 if(!transport->gateway_up || transport->heartbeat_ms <= 0) return;
 if(heartbeat_late(&transport->beatdog, transport->heartbeat_ms, now_ns)) {
  request_retry(transport, beattimeout);
  return;
 }
 if(!transport->heartbeat_due && now_ns >= transport->nextbeat) send_heartbeat(transport);
}
static int64_t clamp_us(int64_t value, int64_t maximum) { return value < 1000 ? 1000 : value > maximum ? maximum : value; }
static int64_t serve_interval_us(voiceconn *transport, int64_t now_ns, int64_t queued_by_ns) {
 int64_t normal_by = now_ns + INT64_C(1'000'000'000);
 if(transport->nextbeat > now_ns && transport->nextbeat < normal_by) normal_by = transport->nextbeat;
 if(transport->handshake_by.active && transport->handshake_by.expires_at_ns > now_ns && transport->handshake_by.expires_at_ns < normal_by)
  normal_by = transport->handshake_by.expires_at_ns;
 if(transport->probing && transport->probetime.next_probe_atns > now_ns && transport->probetime.next_probe_atns < normal_by) normal_by = transport->probetime.next_probe_atns;
 if(!transport->client && !transport->upgrade && !transport->resolution && transport->next_attempt_ns > now_ns && transport->next_attempt_ns < normal_by)
  normal_by = transport->next_attempt_ns;
 if(transport->resolution) return clamp_us((normal_by - now_ns) / INT64_C(1000), INT64_C(100'000));
 int64_t pingleft_n = 0;
 const bool has_keepalive = keepalive_left(&transport->udp_keepalive, now_ns, &pingleft_n);
 const bool control_quiet = transport->gateway_up && atomic_load_explicit(&transport->ready, memory_order_acquire) && !transport->probing && transport->heartbeat_ms > 0 &&
                            queue_empty_gw(&transport->pending_ws) && !transport->outgoing.bytes && !transport->control_valid;
 int64_t next_frame_ns = queued_by_ns;
 bool no_media_deadline = false, refresh_pending = false, refresh_dirty = false;
 int64_t refresh_by_ns = 0;
 if(!control_quiet || queued_by_ns <= now_ns) {
  mtx_lock(&transport->queue_mutex);
  no_media_deadline = transport->paused || (!transport->speaking && !transport->frames.count && !transport->silence_left);
  next_frame_ns = transport->next_frame_ns;
  refresh_pending = transport->speakpending;
  refresh_dirty = transport->speakdirty;
  refresh_by_ns = transport->lastspeak + INT64_C(100'000'000);
  mtx_unlock(&transport->queue_mutex);
 }
 if(control_quiet && (no_media_deadline || (!refresh_pending && !refresh_dirty && next_frame_ns > now_ns))) {
  if(!no_media_deadline && next_frame_ns < normal_by) normal_by = next_frame_ns;
  const int64_t wait_ns = voice_idle_ns(now_ns, normal_by, has_keepalive, pingleft_n);
  return clamp_us(wait_ns / INT64_C(1000), INT64_C(100'000));
 }
 int64_t frame_left = next_frame_ns > now_ns ? next_frame_ns - now_ns : 0;
 if(refresh_pending) {
  if(!frame_left || frame_left > INT64_C(10'000'000)) frame_left = INT64_C(10'000'000);
 } else if(refresh_dirty) {
  if(refresh_by_ns <= now_ns) frame_left = 0;
  else if(!frame_left || frame_left > refresh_by_ns - now_ns) frame_left = refresh_by_ns - now_ns;
 }
 return clamp_us(frame_left / INT64_C(1000), 10000);
}
bool voice_poll_open(voiceconn *transport) {
 if(!gateway_ctx_create(transport)) {
  transport->last_failure = retry_init_error;
  transport->reconnecting = false;
  voice_publish(transport);
  return false;
 }
 RAND_bytes((uint8_t *)&transport->rtp_sequence, sizeof(transport->rtp_sequence));
 RAND_bytes((uint8_t *)&transport->rtp_timestamp, sizeof(transport->rtp_timestamp));
 transport->next_attempt_ns = monotonic_ns();
 transport->reactor_due_ns = 0;
 transport->reactor_event = true;
 transport->reactor_drain = false;
 transport->reactor_poll_fd = wc_borrow_poll(transport->context);
 return true;
}
void voice_poll_close(voiceconn *transport) {
 gateway_ctx_free(transport);
 reset_conn(transport);
 set_connected(transport, false);
 creds_clear(&transport->credentials);
 transport->reconnecting = false;
 voice_publish(transport);
 mtx_lock(&transport->life_mutex);
 atomic_store_explicit(&transport->started, false, memory_order_release);
 cnd_broadcast(&transport->life_cond);
 mtx_unlock(&transport->life_mutex);
}
bool voice_poll_step(voiceconn *transport) {
 if(atomic_load_explicit(&transport->stop_requested, memory_order_acquire) || transport->terminal_close || transport->nonce_unusable) return false;
 bool gateway_event = false;
 if(transport->reactor_event) {
  transport->reactor_event = false;
  webcurl_event events[2];
  size_t count = 0;
  const int64_t now_ms = webcurl_now_ms();
  const webcurl_result polled = webcurl_loop_wait(transport->context, events, _Countof(events), &count, now_ms);
  if(polled != wc_ok && polled != wc_timeout) return false;
  for(size_t i = 0; i < count; ++i)
   if(events[i].token == 1) gateway_event = true;
 }
 const int64_t now_ns = monotonic_ns();
 if(!transport->client && !transport->upgrade && !transport->resolution && now_ns >= transport->next_attempt_ns) gateway_open(transport);
 if((transport->client || transport->upgrade || transport->resolution) && handshake_late(&transport->handshake_by, now_ns) &&
    (!atomic_load_explicit(&transport->ready, memory_order_acquire) || atomic_load_explicit(&transport->awaiting_dave, memory_order_acquire)))
  request_retry(transport, shaketimeout);
 if(gateway_event || transport->reactor_drain || !transport->client || transport->gateway_invalid || transport->peergone || transport->gateway_interest != wc_readable ||
    transport->outgoing.bytes || transport->control_valid || !queue_empty_gw(&transport->pending_ws) || ws_conn_queued(transport->client) ||
    !atomic_load_explicit(&transport->ready, memory_order_acquire))
  gateway_serve(transport, &transport->reactor_drain);
 service_heartbeat(transport, now_ns);
 if(transport->probing) serve_discovery(transport, monotonic_ns());
 serve_keepalive(transport, now_ns);
 refresh_speaking(transport);
 int64_t queued_by_ns = 0;
 voice_send_frames(transport, now_ns, &queued_by_ns);
 if(atomic_load_explicit(&transport->stop_requested, memory_order_acquire) || transport->terminal_close || transport->nonce_unusable) return false;
 const int64_t now = monotonic_ns();
 const int64_t interval_us = transport->gateway_invalid ? 0 : serve_interval_us(transport, now, queued_by_ns);
 transport->reactor_due_ns = now + interval_us * INT64_C(1000);
 return true;
}
bool voice_link_ready(const voiceconn *transport) { return transport && atomic_load_explicit(&transport->ready, memory_order_acquire); }
bool voice_snapshot(voiceconn *transport, voicesnap *snapshot, uint64_t *revision) { return status_load(&transport->status_store, snapshot, revision); }
