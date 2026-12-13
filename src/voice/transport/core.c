// SPDX-License-Identifier: Apache-2.0
#include "clock.h"
#include "voice.h"
#include "../dave/context.h"
#include "../gateway/backoff.h"
#include "../gateway/credentials.h"
#include "../gateway/gateway-limits.h"
#include "../gateway/heartbeat.h"
#include "../gateway/payload.h"
#include "../gateway/queue.h"
#include "../gateway/sequence.h"
#include "crypto.h"
#include "discovery.h"
#include "gateway-link.h"
#include "gateway-messages.h"
#include "nonce.h"
#include "queue.h"
#include "rtp-cipher.h"
#include "send.h"
#include "status.h"
#include "transport-state.h"
#include "udp-keepalive.h"
#include "udp.h"
#include "../timing.h"
#include <threads.h>
#include "event-loop.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
void voice_link_notify(VoiceTransport *transport) { wake_notify(transport->wake_signal); }
void voice_publish(VoiceTransport *transport) {
 publish_voice_status(&transport->status_store, atomic_load_explicit(&transport->connected, memory_order_acquire), atomic_load_explicit(&transport->ready, memory_order_acquire),
                      atomic_load_explicit(&transport->awaiting_dave, memory_order_acquire), atomic_load_explicit(&transport->ping_ms, memory_order_acquire),
                      transport->reconnecting, transport->last_failure, transport->close_code);
 voice_link_notify(transport);
}
static void set_connected(VoiceTransport *transport, bool connected) {
 atomic_store_explicit(&transport->connected, connected, memory_order_release);
 voice_publish(transport);
}
static void set_ready(VoiceTransport *transport, bool ready) {
 const bool previous = atomic_exchange_explicit(&transport->ready, ready, memory_order_acq_rel);
 if(ready) {
  backoff_reset(&transport->retry_backoff);
  transport->reconnecting = false;
  transport->last_failure = reconnect_none;
  transport->pending_failure = reconnect_none;
 }
 if(previous != ready || ready) voice_publish(transport);
}
void wake_serve(VoiceTransport *transport) {
 mtx_lock(&transport->context_mutex);
 if(transport->context) (void)webcurl_loop_wake(transport->context);
 mtx_unlock(&transport->context_mutex);
}
static void close_udp(VoiceTransport *transport) {
 voice_udp_close(transport->udp);
 transport->udp = voice_bad_udp;
 aead_free(transport->aead_context);
 transport->aead_context = nullptr;
 nonces_disable(&transport->nonce_history);
 transport->cipher = voice_cipher_none;
 transport->udp_key_ready = false;
 transport->protocol_selected = false;
 transport->discovery_pending = false;
 transport->ssrc = 0;
 discovery_reset(&transport->discovery_schedule);
 keepalive_reset(&transport->udp_keepalive);
 send_budget_reset(&transport->keepalive_budget);
 send_budget_reset(&transport->udp_send_budget);
 atomic_store_explicit(&transport->ping_ms, -1, memory_order_release);
}
void reset_gateway(VoiceTransport *transport) {
 queue_clear_gw(&transport->pending_ws);
 seq_reset(&transport->gateway_seq);
 heartbeat_reset(&transport->heartbeat_watchdog);
 handshake_reset(&transport->handshake_by);
 transport->speaking = false;
 transport->speaking_pending = false;
 transport->speak_refresh_pending = false;
 transport->speak_refresh_dirty = false;
 transport->last_speak_refresh_ns = 0;
 transport->heartbeat_due = false;
 transport->pending_heartbeat_nonce = 0;
 transport->heartbeat_ms = 0;
 transport->next_heartbeat_ns = 0;
 transport->last_packet_ns = 0;
 transport->rtp_clock_ns = 0;
 transport->silence_left = 0;
 transport->pending_failure = reconnect_none;
 atomic_store_explicit(&transport->awaiting_dave, false, memory_order_release);
}
void reset_conn(VoiceTransport *transport) {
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
 const size_t queued = frameq_count(&transport->frames);
 frameq_clear(&transport->frames);
 transport->counts.discarded += queued;
 transport->sending_frame = false;
 transport->next_frame_ns = 0;
 transport->frame_slot_ns = 0;
 mtx_unlock(&transport->queue_mutex);
 mtx_unlock(&transport->send_mutex);
 reset_gateway(transport);
}
void voice_schedule_retry(VoiceTransport *transport, voice_retry_error failure) {
 transport->last_failure = failure;
 transport->pending_failure = reconnect_none;
 if(transport->terminal_close || transport->nonce_unusable) {
  transport->reconnecting = false;
  voice_publish(transport);
  return;
 }
 const uint32_t ceiling = retry_delay_s(&transport->retry_backoff);
 const uint32_t lower = ceiling > 1 ? ceiling - ceiling / 4U : 1;
 const uint32_t span = ceiling >= lower ? ceiling - lower + 1U : 1;
 uint32_t jitter = 0;
 if(span > 1 && !random_uniform(span, &jitter)) jitter = 0;
 const uint32_t delay_seconds = lower + jitter;
 transport->next_attempt_ns = time_add_sat(monotonic_ns(), (int64_t)delay_seconds * INT64_C(1'000'000'000));
 transport->reconnecting = true;
 voice_publish(transport);
}
void request_retry(VoiceTransport *transport, voice_retry_error failure) {
 if(transport->terminal_close || transport->gateway_peer_closed || (transport->nonce_unusable && failure != retry_bad_nonce)) return;
 if(transport->pending_failure == reconnect_none) {
  transport->pending_failure = failure;
  transport->last_failure = failure;
 }
 transport->reconnecting = true;
 transport->gateway_up = false;
 set_ready(transport, false);
 set_connected(transport, false);
 transport->gateway_invalid = true;
 if(!transport->client && !transport->upgrade && !transport->resolution) voice_schedule_retry(transport, transport->pending_failure);
 else voice_publish(transport);
}
bool queue_speaking(VoiceTransport *transport, bool speaking, gateway_control control) {
 uint8_t payload[256];
 size_t payload_length = 0;
 const payload_status status = payload_speaking(speaking, transport->ssrc, payload, sizeof(payload), &payload_length);
 return queue_payload(transport, status, payload, payload_length, control);
}
void refresh_speaking(VoiceTransport *transport) {
 if(!transport->speak_refresh_dirty || transport->speak_refresh_pending || !transport->speaking || transport->silence_left || transport->speaking_pending ||
    !atomic_load_explicit(&transport->ready, memory_order_acquire) || !transport->udp_key_ready || !transport->dave || !dave_send_ready(transport->dave))
  return;
 const int64_t refresh_deadline = time_add_sat(transport->last_speak_refresh_ns, INT64_C(100'000'000));
 if(monotonic_ns() < refresh_deadline) return;
 if(!queue_speaking(transport, true, speaking_refresh)) return;
 transport->speak_refresh_pending = true;
 transport->speak_refresh_dirty = false;
}
void send_heartbeat(VoiceTransport *transport) {
 if(!transport->gateway_up || transport->heartbeat_ms <= 0) return;
 if(transport->heartbeat_due || !heartbeat_ok(&transport->heartbeat_watchdog)) {
  request_retry(transport, retry_heartbeat_timeout);
  return;
 }
 const int64_t nonce = heartbeat_nonce(&transport->heartbeat_watchdog, wall_ms());
 const int sequence = sequence_ack(&transport->gateway_seq);
 uint8_t payload[256];
 size_t payload_length = 0;
 const payload_status status = payload_heartbeat(nonce, sequence, payload, sizeof(payload), &payload_length);
 if(queue_payload(transport, status, payload, payload_length, control_heartbeat)) {
  transport->heartbeat_due = true;
  transport->pending_heartbeat_nonce = nonce;
  transport->next_heartbeat_ns = time_add_sat(monotonic_ns(), (int64_t)transport->heartbeat_ms * INT64_C(1'000'000));
 }
}
static void queue_select_udp(VoiceTransport *transport, const discovered_addr *address) {
 uint8_t payload[512];
 size_t payload_length = 0;
 const size_t ip_length = strlen(address->ip);
 const payload_status status = payload_select_udp(address->ip, ip_length, address->port, transport->cipher == aes256gcm, payload, sizeof(payload), &payload_length);
 if(queue_payload(transport, status, payload, payload_length, control_none)) transport->protocol_selected = true;
}
void voice_sync_ready(VoiceTransport *transport) {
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
bool voice_start_udp(VoiceTransport *transport, const char *host, size_t host_length, int port) {
 if(port < 1 || port > 65535) return false;
 close_udp(transport);
 transport->udp = udp_connect_ipv4(host, host_length, port);
 return transport->udp != voice_bad_udp;
}
static void serve_discovery(VoiceTransport *transport, int64_t now_ns) {
 if(!transport->discovery_pending || transport->udp == voice_bad_udp) return;
 if(discovery_late(&transport->discovery_schedule, now_ns)) {
  request_retry(transport, retry_udp_discovery);
  return;
 }
 uint8_t response[discovery_size + 1U];
 for(unsigned attempt = 0; attempt < 8; ++attempt) {
  size_t received = 0;
  const udp_recv_result result = udp_recv_datagram(transport->udp, response, sizeof(response), &received);
  if(result == recv_interrupted) continue;
  if(result == recv_would_block) break;
  if(result == recv_fatal_error) {
   request_retry(transport, retry_udp_discovery);
   break;
  }
  discovered_addr address = {};
  if(parse_discovery(response, received, transport->ssrc, &address)) {
   transport->discovery_pending = false;
   discovery_reset(&transport->discovery_schedule);
   keepalive_start(&transport->udp_keepalive, now_ns);
   queue_select_udp(transport, &address);
   return;
  }
 }
 if(!udp_probe_due(&transport->discovery_schedule, now_ns)) return;
 uint8_t request[discovery_size];
 make_discovery(transport->ssrc, request);
 const udp_send_result sent = udp_send_datagram(transport->udp, request, sizeof(request));
 if(sent == send_fatal_error) request_retry(transport, retry_udp_discovery);
}
static void serve_keepalive(VoiceTransport *transport, int64_t now_ns) {
 if(transport->udp == voice_bad_udp) return;
 uint8_t packet[keepalive_size];
 if(!next_keepalive(&transport->udp_keepalive, now_ns, packet)) return;
 const udp_send_result result = udp_send_datagram(transport->udp, packet, sizeof(packet));
 if(send_budget_retry(&transport->keepalive_budget, result)) request_retry(transport, retry_udp_link);
}
static bool heartbeat_late(const heartbeat_watch *watchdog, int heartbeat_ms, int64_t now_ns) {
 if(heartbeat_ms <= 0 || watchdog->count < 2) return false;
 const int64_t timeout_ns = (int64_t)heartbeat_ms * INT64_C(2'000'000);
 return now_ns >= watchdog->pending[0].sent_at_ns && now_ns - watchdog->pending[0].sent_at_ns >= timeout_ns;
}
static void service_heartbeat(VoiceTransport *transport, int64_t now_ns) {
 if(!transport->gateway_up || transport->heartbeat_ms <= 0) return;
 if(heartbeat_late(&transport->heartbeat_watchdog, transport->heartbeat_ms, now_ns)) {
  request_retry(transport, retry_heartbeat_timeout);
  return;
 }
 if(!transport->heartbeat_due && now_ns >= transport->next_heartbeat_ns) send_heartbeat(transport);
}
static int64_t clamp_us(int64_t value, int64_t maximum) { return value < 1000 ? 1000 : value > maximum ? maximum : value; }
static int64_t serve_interval_us(VoiceTransport *transport, int64_t now_ns, int64_t queued_by_ns) {
 int64_t normal_by = time_add_sat(now_ns, INT64_C(1'000'000'000));
 if(transport->next_heartbeat_ns > now_ns && transport->next_heartbeat_ns < normal_by) normal_by = transport->next_heartbeat_ns;
 if(transport->handshake_by.active && transport->handshake_by.expires_at_ns > now_ns && transport->handshake_by.expires_at_ns < normal_by)
  normal_by = transport->handshake_by.expires_at_ns;
 if(transport->discovery_pending && transport->discovery_schedule.next_probe_atns > now_ns && transport->discovery_schedule.next_probe_atns < normal_by)
  normal_by = transport->discovery_schedule.next_probe_atns;
 if(!transport->client && !transport->upgrade && !transport->resolution && transport->next_attempt_ns > now_ns && transport->next_attempt_ns < normal_by)
  normal_by = transport->next_attempt_ns;
 if(transport->resolution) return clamp_us((normal_by - now_ns) / INT64_C(1000), INT64_C(100'000));
 int64_t keepalive_left_count = 0;
 const bool has_keepalive = keepalive_left(&transport->udp_keepalive, now_ns, &keepalive_left_count);
 const bool control_quiet = transport->gateway_up && atomic_load_explicit(&transport->ready, memory_order_acquire) && !transport->discovery_pending &&
                            transport->heartbeat_ms > 0 && queue_empty_gw(&transport->pending_ws) && !transport->outgoing.bytes && !transport->control_valid;
 int64_t next_frame_ns = queued_by_ns;
 bool no_media_deadline = false, refresh_pending = false, refresh_dirty = false;
 int64_t refresh_by_ns = 0;
 if(!control_quiet || queued_by_ns <= now_ns) {
  mtx_lock(&transport->queue_mutex);
  no_media_deadline = transport->paused || (!transport->speaking && !frameq_count(&transport->frames) && !transport->silence_left);
  next_frame_ns = transport->next_frame_ns;
  refresh_pending = transport->speak_refresh_pending;
  refresh_dirty = transport->speak_refresh_dirty;
  refresh_by_ns = time_add_sat(transport->last_speak_refresh_ns, INT64_C(100'000'000));
  mtx_unlock(&transport->queue_mutex);
 }
 if(control_quiet && (no_media_deadline || (!refresh_pending && !refresh_dirty && next_frame_ns > now_ns))) {
  if(!no_media_deadline && next_frame_ns < normal_by) normal_by = next_frame_ns;
  const int64_t wait_ns = voice_idle_ns(now_ns, normal_by, has_keepalive, keepalive_left_count);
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
bool voice_poll_open(VoiceTransport *transport) {
 if(!gateway_ctx_create(transport) || !crypto_random(&transport->rtp_sequence, sizeof(transport->rtp_sequence)) ||
    !crypto_random(&transport->rtp_timestamp, sizeof(transport->rtp_timestamp))) {
  transport->last_failure = retry_init_error;
  transport->reconnecting = false;
  voice_publish(transport);
  return false;
 }
 transport->next_attempt_ns = monotonic_ns();
 transport->reactor_due_ns = 0;
 transport->reactor_event = true;
 transport->reactor_drain = false;
 transport->reactor_poll_fd = wc_borrow_poll(transport->context);
 return true;
}
void voice_poll_close(VoiceTransport *transport) {
 gateway_ctx_free(transport);
 reset_conn(transport);
 set_ready(transport, false);
 set_connected(transport, false);
 atomic_store_explicit(&transport->awaiting_dave, false, memory_order_release);
 creds_clear(&transport->credentials);
 transport->reconnecting = false;
 transport->pending_failure = reconnect_none;
 voice_publish(transport);
 mtx_lock(&transport->life_mutex);
 atomic_store_explicit(&transport->started, false, memory_order_release);
 transport->thread_created = false;
 cnd_broadcast(&transport->life_cond);
 mtx_unlock(&transport->life_mutex);
}
bool voice_poll_step(VoiceTransport *transport) {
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
  request_retry(transport, retry_handshake_timeout);
 if(gateway_event || transport->reactor_drain || !transport->client || transport->gateway_invalid || transport->gateway_peer_closed || transport->gateway_interest != wc_readable ||
    transport->outgoing.bytes || transport->control_valid || !queue_empty_gw(&transport->pending_ws) || ws_conn_queued(transport->client) ||
    !atomic_load_explicit(&transport->ready, memory_order_acquire))
  gateway_serve(transport, &transport->reactor_drain);
 service_heartbeat(transport, now_ns);
 if(transport->discovery_pending) serve_discovery(transport, monotonic_ns());
 serve_keepalive(transport, now_ns);
 refresh_speaking(transport);
 int64_t queued_by_ns = 0;
 voice_send_frames(transport, now_ns, &queued_by_ns);
 if(atomic_load_explicit(&transport->stop_requested, memory_order_acquire) || transport->terminal_close || transport->nonce_unusable) return false;
 const int64_t now = monotonic_ns();
 const int64_t interval_us = transport->gateway_invalid ? 0 : serve_interval_us(transport, now, queued_by_ns);
 transport->reactor_due_ns = time_add_sat(now, interval_us * INT64_C(1000));
 return true;
}
bool voice_link_ready(const VoiceTransport *transport) { return transport && atomic_load_explicit(&transport->ready, memory_order_acquire); }
bool voice_snapshot(const VoiceTransport *transport, voice_status_snapshot *snapshot, uint64_t *revision) { return status_load(&transport->status_store, snapshot, revision); }
