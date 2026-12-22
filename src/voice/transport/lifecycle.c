// SPDX-License-Identifier: Apache-2.0
#include "transport-state.h"
#include "../gateway/credentials.h"
#include "crypto.h"
#include "gateway-link.h"
#include "reactor.h"
#include "send.h"
#include "udp.h"
#include "wake-signal.h"
#include <stdatomic.h>
#include <stddefer.h>
#include <stdlib.h>
#include <threads.h>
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
VoiceTransport *voice_link_create(const voice_config *config) {
 VoiceTransport *transport = calloc(1, sizeof(*transport));
 if(!transport) return nullptr;
 mtx_init(&transport->life_mutex, mtx_plain);
 cnd_init(&transport->life_cond);
 mtx_init(&transport->send_mutex, mtx_plain);
 mtx_init(&transport->queue_mutex, mtx_plain);
 mtx_init(&transport->context_mutex, mtx_plain);
 status_init(&transport->status_store);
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
 wake_retain(config->wake_signal);
 transport->wake_signal = config->wake_signal;
 return transport;
}
voice_result voice_link_connect(VoiceTransport *transport, const voice_creds *credentials) {
 {
  mtx_lock(&transport->life_mutex);
  defer mtx_unlock(&transport->life_mutex);
  if(!creds_copy(&transport->credentials, credentials)) return voice_bad_creds;
  status_start_conn(&transport->status_store);
  atomic_store_explicit(&transport->started, true, memory_order_release);
  if(!reactor_submit(transport)) {
   atomic_store_explicit(&transport->started, false, memory_order_release);
   return voice_thread_error;
  }
 }
 voice_link_notify(transport);
 return voice_ok;
}
void voice_link_free(VoiceTransport *transport) {
 atomic_store_explicit(&transport->stop_requested, true, memory_order_release);
 wake_serve(transport);
 mtx_lock(&transport->life_mutex);
 while(atomic_load_explicit(&transport->started, memory_order_acquire)) cnd_wait(&transport->life_cond, &transport->life_mutex);
 mtx_unlock(&transport->life_mutex);
 creds_clear(&transport->credentials);
 wake_free(transport->wake_signal);
 queue_clear_gw(&transport->pending_ws);
 frameq_clear(&transport->frames);
 destroy_link(transport);
}
