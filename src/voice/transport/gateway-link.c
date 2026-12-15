// SPDX-License-Identifier: Apache-2.0
#include "byte-order.h"
#include "gateway-link.h"
#include "send.h"
#include "../gateway/close-policy.h"
#include "../gateway/gateway-limits.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static bool queue_ws(VoiceTransport *transport, int opcode, const uint8_t *payload, size_t payload_length, gateway_control control) {
 if(!transport->gateway_up || !transport->client) return false;
 if(!queue_push_gw(&transport->pending_ws, opcode, payload, payload_length, control)) {
  request_retry(transport, retry_protocol_error);
  return false;
 }
 return true;
}
bool queue_payload(VoiceTransport *transport, payload_status status, const uint8_t *payload, size_t payload_length, gateway_control control) {
 if(status != payload_ok || !payload_length || payload_length > gateway_msg_max - 1U) {
  request_retry(transport, retry_protocol_error);
  return false;
 }
 return queue_ws(transport, -1, payload, payload_length, control);
}
static void dave_send_binary(void *user_data, uint8_t opcode, const uint8_t *data, size_t length) {
 VoiceTransport *transport = (VoiceTransport *)user_data;
 if(!length || length >= gateway_msg_max - 1U) return;
 queue_ws(transport, opcode, data, length, control_none);
}
static void dave_send_json(void *user_data, int opcode, int transition_id) {
 VoiceTransport *transport = (VoiceTransport *)user_data;
 if(transition_id < 0 || transition_id > UINT16_MAX || opcode < 0 || opcode > 255) return;
 uint8_t payload[128];
 const int length = snprintf((char *)payload, sizeof(payload), "{\"op\":%d,\"d\":{\"transition_id\":%d}}", opcode, transition_id);
 if(length <= 0 || (size_t)length >= sizeof(payload)) {
  request_retry(transport, retry_protocol_error);
  return;
 }
 queue_ws(transport, -1, payload, (size_t)length, control_none);
}
static void queue_identify(VoiceTransport *transport) {
 if(!transport->dave) return;
 const gateway_creds *credentials = &transport->credentials;
 uint8_t payload[2U * (4096UL + 512UL) + 256U];
 size_t payload_length = 0;
 const payload_status status = payload_identify(credentials->guild_id, strlen(credentials->guild_id), credentials->bot_user_id, strlen(credentials->bot_user_id),
                                                credentials->auth + credentials->token_length + 1U, credentials->session_length, credentials->auth, credentials->token_length,
                                                dave_max_version(transport->dave), payload, sizeof(payload), &payload_length);
 queue_payload(transport, status, payload, payload_length, control_none);
}
static void close_gateway(VoiceTransport *transport) {
 resolve_release(transport->resolution);
 transport->resolution = nullptr;
 if(transport->gateway_fd != bad_socket && webcurl_loop_remove(transport->context, transport->gateway_fd) != wc_ok) transport->last_failure = retry_service_error;
 transport->gateway_fd = bad_socket;
 transport->gateway_interest = 0;
 upgrade_free(transport->upgrade);
 transport->upgrade = nullptr;
 gateway_ws_free(transport->client);
 transport->client = nullptr;
 gateway_message_clear(&transport->outgoing);
 transport->control_valid = false;
 transport->gateway_invalid = false;
 transport->gateway_peer_closed = false;
 transport->gateway_terminal_close = false;
}
static void gateway_failed(VoiceTransport *transport, voice_retry_error fallback) {
 const voice_retry_error failure = transport->pending_failure == reconnect_none ? fallback : transport->pending_failure;
 close_gateway(transport);
 reset_conn(transport);
 if(!atomic_load_explicit(&transport->stop_requested, memory_order_acquire)) voice_schedule_retry(transport, failure);
}
static bool peer_close_drained(VoiceTransport *transport, webcurl_result result) {
 if(result != wc_done) return false;
 const bool terminal = transport->gateway_terminal_close;
 if(terminal) {
  transport->terminal_close = true;
  transport->pending_failure = retry_final_close;
 }
 gateway_failed(transport, terminal ? retry_final_close : retry_gateway_conn);
 return true;
}
bool gateway_ctx_create(VoiceTransport *transport) {
 SSL_CTX *tls = tls_client_ctx();
 webcurl_loop *loop = webcurl_loop_create();
 if(!tls || !loop) {
  SSL_CTX_free(tls);
  webcurl_loop_free(loop);
  return false;
 }
 mtx_lock(&transport->context_mutex);
 transport->context = loop;
 transport->tls_context = tls;
 mtx_unlock(&transport->context_mutex);
 return true;
}
void gateway_ctx_free(VoiceTransport *transport) {
 close_gateway(transport);
 mtx_lock(&transport->context_mutex);
 webcurl_loop *loop = transport->context;
 transport->context = nullptr;
 mtx_unlock(&transport->context_mutex);
 webcurl_loop_free(loop);
 SSL_CTX_free(transport->tls_context);
 transport->tls_context = nullptr;
}
void gateway_open(VoiceTransport *transport) {
 if(!transport->context || transport->client || transport->upgrade || transport->resolution || transport->terminal_close || transport->nonce_unusable) return;
 reset_conn(transport);
 transport->gateway_invalid = false;
 backoff_attempt(&transport->retry_backoff);
 transport->dave =
 dave_ctx_create(transport->credentials.bot_user_id, strlen(transport->credentials.bot_user_id), transport->credentials.channel_id, transport, dave_send_binary, dave_send_json);
 if(!transport->dave) {
  voice_schedule_retry(transport, retry_init_error);
  return;
 }
 webcurl_url url = {.port = (uint16_t)transport->credentials.endpoint.port, .tls = true};
 memcpy(url.host, transport->credentials.endpoint.host, transport->credentials.endpoint.host_length + 1U);
 transport->resolution = resolve_start(&url, transport->context);
 if(!transport->resolution) {
  gateway_failed(transport, retry_gateway_conn);
  return;
 }
 handshake_begin(&transport->handshake_by, monotonic_ns());
 voice_publish(transport);
}
static void serve_resolve(VoiceTransport *transport) {
 const webcurl_address *addresses;
 size_t count;
 const webcurl_result resolved = resolve_poll(transport->resolution, &addresses, &count);
 if(resolved == wc_more) return;
 if(resolved != wc_ok) {
  gateway_failed(transport, retry_gateway_conn);
  return;
 }
 webcurl_url url = {.port = (uint16_t)transport->credentials.endpoint.port, .tls = true};
 memcpy(url.host, transport->credentials.endpoint.host, transport->credentials.endpoint.host_length + 1U);
 char authority[url_host_max + 8U];
 size_t auth_len;
 if(webcurl_url_authority(&url, authority, sizeof(authority), &auth_len) != wc_ok) {
  gateway_failed(transport, retry_gateway_conn);
  return;
 }
 const gateway_endpoint *endpoint = &transport->credentials.endpoint;
 const webcurl_bytes target = {(const uint8_t *)endpoint->target, endpoint->target_length};
 for(size_t i = 0; i < count; ++i) {
  const size_t index = transport->address_cursor % count;
  transport->address_cursor = (index + 1U) % count;
  const webcurl_address *address = &addresses[index];
  webcurl_result result;
  webcurl_stream *stream = stream_connect((const struct sockaddr *)&address->address, address->length, transport->tls_context, url.host, &result);
  if(!stream) continue;
  transport->upgrade = upgrade_create(stream, (webcurl_bytes){(const uint8_t *)authority, auth_len}, target, http_max_head, 16384);
  if(transport->upgrade) break;
 }
 resolve_release(transport->resolution);
 transport->resolution = nullptr;
 if(!transport->upgrade) {
  gateway_failed(transport, retry_gateway_conn);
  return;
 }
 const int fd = upgrade_fd(transport->upgrade);
 const uint32_t interest = wc_readable | wc_writable;
 if(webcurl_loop_add(transport->context, fd, 1, interest) != wc_ok) {
  gateway_failed(transport, retry_service_error);
  return;
 }
 transport->gateway_fd = fd;
 transport->gateway_interest = interest;
 voice_publish(transport);
}
static bool wait_interest(webcurl_result result, uint32_t *interest) {
 switch(result) {
 case wc_want_read: *interest |= wc_readable; return true;
 case wc_want_write: *interest |= wc_writable; return true;
 case wc_more: *interest |= wc_readable | wc_writable; return true;
 case wc_ok: return true;
 default: return false;
 }
}
static void gateway_sent(VoiceTransport *transport) {
 if(!transport->control_valid) return;
 const gateway_control control = transport->sending_control;
 transport->control_valid = false;
 if(control == control_heartbeat) {
  if(!transport->heartbeat_due || !heartbeat_sent(&transport->heartbeat_watchdog, transport->pending_heartbeat_nonce, monotonic_ns())) {
   request_retry(transport, retry_heartbeat_timeout);
   return;
  }
  transport->heartbeat_due = false;
  transport->pending_heartbeat_nonce = 0;
 } else if(control == speaking_start) {
  transport->speaking = true;
  transport->speaking_pending = false;
  transport->speak_refresh_dirty = false;
 } else if(control == speaking_refresh) {
  transport->speak_refresh_pending = false;
  transport->last_speak_refresh_ns = monotonic_ns();
 }
 voice_publish(transport);
}
void gateway_serve(VoiceTransport *transport, bool *drain_pending) {
 *drain_pending = false;
 if(transport->gateway_invalid && !transport->gateway_peer_closed) {
  gateway_failed(transport, retry_gateway_conn);
  return;
 }
 if(transport->resolution) serve_resolve(transport);
 if(!transport->upgrade && !transport->client) return;
 uint32_t interest = 0;
 if(transport->upgrade) {
  const webcurl_result result = upgrade_step(transport->upgrade);
  if(result == wc_done) {
   transport->client = upgrade_take(transport->upgrade, gateway_msg_max, gateway_msg_max + 139U, 16384);
   upgrade_free(transport->upgrade);
   transport->upgrade = nullptr;
   if(!transport->client) goto failure;
   transport->gateway_up = true;
   queue_identify(transport);
   voice_publish(transport);
  } else if(!wait_interest(result, &interest)) {
   goto failure;
  }
 }
 if(transport->client && (!transport->gateway_invalid || transport->gateway_peer_closed)) {
  if(transport->gateway_peer_closed) {
   const webcurl_result flushed = ws_conn_flush(transport->client);
   if(peer_close_drained(transport, flushed)) return;
   if(!wait_interest(flushed, &interest)) goto failure;
   goto update_interest;
  }
  webcurl_result result = ws_conn_flush(transport->client);
  if(!wait_interest(result, &interest)) goto failure;
  if(!ws_conn_queued(transport->client)) gateway_sent(transport);
  if(!transport->gateway_invalid && !transport->control_valid && !ws_conn_queued(transport->client)) {
   if(!transport->outgoing.bytes && !queue_empty_gw(&transport->pending_ws) && !queue_pop_gw(&transport->pending_ws, &transport->outgoing)) goto failure;
   if(transport->outgoing.bytes) {
    gateway_message *message = &transport->outgoing;
    result = ws_conn_send(transport->client, message->binary ? 2 : 1, (webcurl_bytes){message->bytes, message->length});
    if(result == wc_ok) {
     transport->sending_control = message->control;
     transport->control_valid = true;
     gateway_message_clear(message);
     result = ws_conn_flush(transport->client);
     if(!wait_interest(result, &interest)) goto failure;
     if(!ws_conn_queued(transport->client)) gateway_sent(transport);
    } else if(!wait_interest(result, &interest)) {
     goto failure;
    }
   }
  }
  for(unsigned i = 0; i < 32 && !transport->gateway_invalid; ++i) {
   webcurl_ws_event event = {};
   result = ws_conn_recv(transport->client, &event);
   if(result == wc_message) {
    if(event.opcode == 2) gateway_on_binary(transport, event.data.data, event.data.len);
    else gateway_on_json(transport, event.data.data, event.data.len);
   } else if(result == wc_close) {
    const uint16_t code = event.data.len >= 2 ? read_be16(event.data.data) : 0;
    transport->gateway_peer_closed = true;
    transport->gateway_terminal_close = close_stops_retry(code);
    transport->close_code = code;
    reset_conn(transport);
    transport->control_valid = false;
    gateway_message_clear(&transport->outgoing);
    if(transport->gateway_terminal_close) transport->pending_failure = retry_final_close;
    const webcurl_result flushed = ws_conn_flush(transport->client);
    if(peer_close_drained(transport, flushed)) return;
    if(!wait_interest(flushed, &interest)) goto failure;
    break;
   } else if(result != wc_ping && result != wc_pong) {
    if(!wait_interest(result, &interest)) goto failure;
    break;
   }
   if(i == 31) {
    *drain_pending = true;
    interest |= wc_readable | wc_writable;
   }
  }
 }
 if(transport->gateway_invalid && !transport->gateway_peer_closed) goto failure;
 if(transport->client && !transport->gateway_peer_closed && !transport->control_valid && !ws_conn_queued(transport->client) &&
    (transport->outgoing.bytes || !queue_empty_gw(&transport->pending_ws)))
  interest |= wc_writable;
update_interest:
 if(!interest) interest = wc_readable;
 if(transport->gateway_interest != interest) {
  if(webcurl_loop_modify(transport->context, transport->gateway_fd, 1, interest) != wc_ok) goto failure;
  transport->gateway_interest = interest;
 }
 return;
failure:
 if(transport->gateway_peer_closed && transport->gateway_terminal_close) {
  transport->terminal_close = true;
  transport->pending_failure = retry_final_close;
 }
 gateway_failed(transport, retry_gateway_conn);
}
