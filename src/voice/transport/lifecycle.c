// SPDX-License-Identifier: Apache-2.0
#include "transport-state.h"
#include "../gateway/credentials.h"
#include "../gateway/gateway-limits.h"
#include "crypto.h"
#include "gateway-link.h"
#include "reactor.h"
#include "send.h"
#include "udp.h"
#include "wake-signal.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <threads.h>
static void set_error(voice_error *error, voice_error_kind kind, const char *detail) {
 *error = (voice_error){
 .kind = kind,
 .detail = detail,
 };
}
static void destroy_link(VoiceTransport *transport) {
 status_free(&transport->status_store);
 mtx_destroy(&transport->queue_mutex);
 mtx_destroy(&transport->context_mutex);
 mtx_destroy(&transport->send_mutex);
 cnd_destroy(&transport->life_cond);
 mtx_destroy(&transport->life_mutex);
 nonces_free(&transport->nonce_history);
 aead_free(transport->aead_context);
 free(transport);
}
VoiceTransport *voice_link_create(const voice_config *config, voice_error *error) {
 set_error(error, error_bad_creds, nullptr);
 VoiceTransport *transport = calloc(1, sizeof(*transport));
 if(!transport) {
  set_error(error, voice_error_link, "transport allocation failed");
  return nullptr;
 }
 mtx_init(&transport->life_mutex, mtx_plain);
 cnd_init(&transport->life_cond);
 mtx_init(&transport->send_mutex, mtx_plain);
 mtx_init(&transport->queue_mutex, mtx_plain);
 mtx_init(&transport->context_mutex, mtx_plain);
 status_init(&transport->status_store);
 queue_init_gw(&transport->pending_ws, gateway_msg_max, queue_cap_gw, 256UL * 1024UL);
 transport->stop_speaking = config->stop_speaking;
 transport->udp = voice_bad_udp;
 transport->cipher = voice_cipher_none;
 atomic_init(&transport->started, false);
 atomic_init(&transport->stop_requested, false);
 atomic_init(&transport->connected, false);
 atomic_init(&transport->ready, false);
 atomic_init(&transport->awaiting_dave, false);
 atomic_init(&transport->ping_ms, -1);
 transport->gateway_fd = bad_socket;
 if(!wake_retain(config->wake_signal)) goto init_failed;
 transport->wake_signal = config->wake_signal;
 return transport;
init_failed:
 set_error(error, voice_error_link, "transport initialization failed");
 destroy_link(transport);
 return nullptr;
}
voice_result voice_link_connect(VoiceTransport *transport, const voice_creds *credentials, voice_error *error) {
 set_error(error, error_bad_creds, nullptr);
 mtx_lock(&transport->life_mutex);
 if(on_reactor_thread() && transport->join_in_progress) {
  mtx_unlock(&transport->life_mutex);
  set_error(error, voice_error_link, "transport disconnect is pending");
  return voice_wrong_thread;
 }
 while(transport->join_in_progress) cnd_wait(&transport->life_cond, &transport->life_mutex);
 if(atomic_load_explicit(&transport->started, memory_order_acquire)) {
  mtx_unlock(&transport->life_mutex);
  return voice_already_running;
 }
 creds_clear(&transport->credentials);
 if(!creds_copy(&transport->credentials, credentials)) {
  mtx_unlock(&transport->life_mutex);
  set_error(error, error_bad_creds, "invalid Discord voice credentials");
  return voice_bad_creds;
 }
 atomic_store_explicit(&transport->stop_requested, false, memory_order_release);
 atomic_store_explicit(&transport->connected, false, memory_order_release);
 atomic_store_explicit(&transport->ready, false, memory_order_release);
 atomic_store_explicit(&transport->ping_ms, -1, memory_order_release);
 transport->address_cursor = 0;
 transport->terminal_close = false;
 transport->nonce_unusable = false;
 transport->reconnecting = false;
 transport->last_failure = reconnect_none;
 transport->next_attempt_ns = 0;
 transport->gateway_up = false;
 reset_gateway(transport);
 transport->protocol_selected = false;
 transport->discovery_pending = false;
 transport->udp_key_ready = false;
 transport->udp = voice_bad_udp;
 transport->cipher = voice_cipher_none;
 backoff_reset(&transport->retry_backoff);
 mtx_lock(&transport->send_mutex);
 mtx_lock(&transport->queue_mutex);
 transport->next_frame_ns = 0;
 transport->frame_slot_ns = 0;
 transport->paused = false;
 transport->sending_frame = false;
 transport->counts = (framestats){};
 transport->refill_streak = 0;
 frameq_clear(&transport->frames);
 mtx_unlock(&transport->queue_mutex);
 mtx_unlock(&transport->send_mutex);
 discovery_reset(&transport->discovery_schedule);
 keepalive_reset(&transport->udp_keepalive);
 send_budget_reset(&transport->keepalive_budget);
 send_budget_reset(&transport->udp_send_budget);
 nonces_disable(&transport->nonce_history);
 status_start_conn(&transport->status_store);
 atomic_store_explicit(&transport->started, true, memory_order_release);
 if(!reactor_submit(transport)) {
  atomic_store_explicit(&transport->started, false, memory_order_release);
  creds_clear(&transport->credentials);
  mtx_unlock(&transport->life_mutex);
  set_error(error, voice_error_link, "transport worker creation failed");
  return voice_thread_error;
 }
 transport->thread_created = true;
 mtx_unlock(&transport->life_mutex);
 voice_link_notify(transport);
 return voice_ok;
}
static void close_link(VoiceTransport *transport) {
 mtx_lock(&transport->life_mutex);
 while(transport->join_in_progress) cnd_wait(&transport->life_cond, &transport->life_mutex);
 atomic_store_explicit(&transport->stop_requested, true, memory_order_release);
 if(transport->thread_created) {
  transport->join_in_progress = true;
  mtx_unlock(&transport->life_mutex);
  wake_serve(transport);
  mtx_lock(&transport->life_mutex);
  while(transport->thread_created) cnd_wait(&transport->life_cond, &transport->life_mutex);
  transport->join_in_progress = false;
  cnd_broadcast(&transport->life_cond);
 }
 creds_clear(&transport->credentials);
 mtx_unlock(&transport->life_mutex);
}
voice_result voice_link_free(VoiceTransport *transport) {
 if(on_reactor_thread()) return voice_wrong_thread;
 close_link(transport);
 wake_free(transport->wake_signal);
 queue_clear_gw(&transport->pending_ws);
 frameq_clear(&transport->frames);
 destroy_link(transport);
 return voice_ok;
}
