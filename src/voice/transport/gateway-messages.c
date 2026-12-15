// SPDX-License-Identifier: Apache-2.0
#include "byte-order.h"
#include "gateway-link.h"
#include "gateway-messages.h"
#include "../dave/context.h"
#include "../gateway/json.h"
#include "../gateway/sequence.h"
#include "../timing.h"
#include "crypto.h"
#include "rtp-cipher.h"
#include "send.h"
#include "udp.h"
#include <stdatomic.h>
#include <string.h>
static bool json_string_equals(const yyjson_val *value, const char *expected) {
 if(!yyjson_is_str(value)) return false;
 const size_t length = yyjson_get_len(value);
 return length == strlen(expected) && memcmp(yyjson_get_str(value), expected, length) == 0;
}
void gateway_on_json(VoiceTransport *transport, const uint8_t *bytes, size_t length) {
 if(!bytes) return;
 yyjson_doc *document = json_parse_gw(bytes, length);
 if(!document) {
  request_retry(transport, retry_protocol_error);
  return;
 }
 const yyjson_val *root = yyjson_doc_get_root(document);
 uint64_t opcode_value = 0;
 if(!uint_field(root, "op", UINT8_MAX, &opcode_value)) {
  yyjson_doc_free(document);
  request_retry(transport, retry_protocol_error);
  return;
 }
 const uint8_t opcode = (uint8_t)opcode_value;
 bool sequence_gap = false;
 uint64_t sequence_value = 0;
 const bool sequence_valid = uint_field(root, "seq", UINT16_MAX, &sequence_value);
 const bool sequence_fresh = sequence_valid && seq_observe(&transport->gateway_seq, (uint16_t)sequence_value, &sequence_gap);
 if(sequence_gap || (!sequence_valid && yyjson_obj_get(root, "seq"))) {
  yyjson_doc_free(document);
  request_retry(transport, retry_protocol_error);
  return;
 }
 const yyjson_val *data = yyjson_obj_get(root, "d");
 switch(opcode) {
 case 8: {
  int interval = 0;
  const yyjson_val *version = yyjson_obj_get(data, "v");
  uint64_t gateway_version = 8;
  if(transport->heartbeat_ms || !heartbeat_interval(yyjson_obj_get(data, "heartbeat_interval"), &interval) ||
     (version && (!gateway_unsigned(version, 8, &gateway_version) || gateway_version != 8))) {
   request_retry(transport, retry_protocol_error);
   break;
  }
  transport->heartbeat_ms = interval;
  transport->next_heartbeat_ns = monotonic_ns();
  send_heartbeat(transport);
  voice_sync_ready(transport);
  break;
 }
 case 6: {
  uint64_t nonce_value = 0;
  if(!uint_field(data, "t", INT64_MAX, &nonce_value)) {
   request_retry(transport, retry_protocol_error);
   break;
  }
  int64_t rtt_ms = -1;
  if(heartbeat_ack(&transport->heartbeat_watchdog, (int64_t)nonce_value, monotonic_ns(), &rtt_ms)) atomic_store_explicit(&transport->ping_ms, rtt_ms, memory_order_release);
  voice_publish(transport);
  break;
 }
 case 2: {
  if(!transport->gateway_up || transport->heartbeat_ms <= 0 || !transport->dave || transport->protocol_selected || transport->discovery_pending ||
     transport->udp != voice_bad_udp) {
   request_retry(transport, retry_protocol_error);
   break;
  }
  uint64_t ssrc_value = 0;
  uint64_t port_value = 0;
  const yyjson_val *ip_value = yyjson_obj_get(data, "ip");
  const yyjson_val *modes = yyjson_obj_get(data, "modes");
  if(!uint_field(data, "ssrc", UINT32_MAX, &ssrc_value) || !ssrc_value || !uint_field(data, "port", UINT16_MAX, &port_value) || !port_value || !yyjson_is_str(ip_value) ||
     !yyjson_is_arr(modes)) {
   request_retry(transport, retry_protocol_error);
   break;
  }
  const char *ip = yyjson_get_str(ip_value);
  const size_t ip_length = yyjson_get_len(ip_value);
  bool aes_advertised = false;
  bool xchacha_offered = false;
  size_t mode_index = 0;
  size_t mode_max = 0;
  const yyjson_val *mode = nullptr;
  yyjson_arr_foreach(modes, mode_index, mode_max, mode) {
   aes_advertised |= json_string_equals(mode, "aead_aes256_gcm_rtpsize");
   xchacha_offered |= json_string_equals(mode, "aead_xchacha20_poly1305_rtpsize");
  }
  const voice_cipher selected_cipher = pick_cipher(aes_advertised, xchacha_offered, has_aesgcm());
  if(!transport->dave || selected_cipher == voice_cipher_none || !voice_start_udp(transport, ip, ip_length, (int)port_value)) {
   request_retry(transport, retry_udp_link);
   break;
  }
  transport->cipher = selected_cipher;
  transport->ssrc = (uint32_t)ssrc_value;
  dave_audio_ssrc(transport->dave, transport->ssrc);
  discovery_begin(&transport->discovery_schedule, monotonic_ns());
  transport->discovery_pending = true;
  break;
 }
 case 4: {
  const yyjson_val *mode = yyjson_obj_get(data, "mode");
  uint64_t version_value = 0;
  const char *expected_mode = transport->cipher == aes256gcm ? "aead_aes256_gcm_rtpsize" : "aead_xchacha20_poly1305_rtpsize";
  uint8_t secret[crypto_key_bytes] = {};
  const uint16_t max_dave_version = dave_max_version(transport->dave);
  const bool valid_version = transport->dave && uint_field(data, "dave_protocol_version", max_dave_version, &version_value);
  const bool valid_secret = gateway_read_key(data, secret);
  if(!transport->protocol_selected || transport->udp == voice_bad_udp || transport->udp_key_ready || transport->aead_context || transport->cipher == voice_cipher_none ||
     !json_string_equals(mode, expected_mode) || !valid_version || !valid_secret) {
   request_retry(transport, retry_crypto_error);
   break;
  }
  if(!nonces_install(&transport->nonce_history, secret, sizeof(secret))) {
   transport->nonce_unusable = true;
   request_retry(transport, retry_bad_nonce);
   break;
  }
  transport->aead_context = aead_create();
  if(!transport->aead_context || !aead_set_key(transport->aead_context, transport->cipher == xchacha20poly1305, secret, sizeof(secret))) {
   request_retry(transport, retry_crypto_error);
   break;
  }
  dave_session(transport->dave, (uint16_t)version_value);
  transport->udp_key_ready = true;
  if(transport->heartbeat_ms > 0) handshake_begin(&transport->handshake_by, monotonic_ns());
  voice_sync_ready(transport);
  break;
 }
 case 11: {
  if(sequence_valid && !sequence_fresh) break;
  const yyjson_val *user_ids = yyjson_obj_get(data, "user_ids");
  if(!transport->dave || !yyjson_is_arr(user_ids)) {
   request_retry(transport, retry_protocol_error);
   break;
  }
  bool valid_users = true;
  size_t user_index = 0;
  size_t user_max = 0;
  const yyjson_val *user = nullptr;
  yyjson_arr_foreach(user_ids, user_index, user_max, user) {
   const char *text = yyjson_get_str(user);
   const size_t user_length = yyjson_get_len(user);
   if(!yyjson_is_str(user) || !gateway_snowflake(text, user_length, nullptr)) {
    valid_users = false;
    break;
   }
   dave_user_joined(transport->dave, text, user_length);
  }
  if(!valid_users) {
   request_retry(transport, retry_protocol_error);
   break;
  }
  voice_sync_ready(transport);
  break;
 }
 case 12: {
  if(sequence_valid && !sequence_fresh) break;
  const yyjson_val *user = yyjson_obj_get(data, "user_id");
  if(yyjson_is_str(user) && yyjson_get_len(user) && transport->speaking && !transport->silence_left && !transport->speaking_pending &&
     atomic_load_explicit(&transport->ready, memory_order_acquire) && transport->udp_key_ready && transport->dave && dave_send_ready(transport->dave)) {
   transport->speak_refresh_dirty = true;
   refresh_speaking(transport);
  }
  break;
 }
 case 13: {
  if(sequence_valid && !sequence_fresh) break;
  const yyjson_val *user = yyjson_obj_get(data, "user_id");
  const char *user_id = yyjson_get_str(user);
  const size_t user_id_length = yyjson_get_len(user);
  if(!transport->dave || !gateway_snowflake(user_id, user_id_length, nullptr)) {
   request_retry(transport, retry_protocol_error);
   break;
  }
  dave_user_left(transport->dave, user_id, user_id_length);
  voice_sync_ready(transport);
  break;
 }
 case 21:
 case 22:
 case 24: {
  if(sequence_valid && !sequence_fresh) break;
  uint64_t transition_id = 0;
  uint64_t version = 0;
  uint64_t epoch = 0;
  const bool has_transition = yyjson_obj_get(data, "transition_id") != nullptr;
  const bool transition_valid = (opcode == 24 && !has_transition) || uint_field(data, "transition_id", UINT16_MAX, &transition_id);
  const uint16_t max_version = dave_max_version(transport->dave);
  const bool version_valid = opcode == 22 || uint_field(data, "protocol_version", max_version, &version);
  const bool epoch_valid = opcode != 24 || (uint_field(data, "epoch", UINT32_MAX, &epoch) && epoch && (has_transition || epoch == 1));
  if(!transport->dave || !transition_valid || !version_valid || !epoch_valid) {
   request_retry(transport, retry_protocol_error);
   break;
  }
  if(opcode == 21) dave_prepare(transport->dave, (int)transition_id, (uint16_t)version);
  else if(opcode == 22) dave_execute(transport->dave, (int)transition_id);
  else prepare_epoch(transport->dave, (int)transition_id, (uint32_t)epoch, (uint16_t)version);
  voice_sync_ready(transport);
  break;
 }
 }
 yyjson_doc_free(document);
}
void gateway_on_binary(VoiceTransport *transport, const uint8_t *bytes, size_t length) {
 if(!bytes) return;
 if(length < 3 || !transport->dave) {
  request_retry(transport, retry_protocol_error);
  return;
 }
 const uint16_t sequence = read_be16(bytes);
 bool gap = false;
 if(!seq_observe(&transport->gateway_seq, sequence, &gap)) return;
 if(gap) {
  request_retry(transport, retry_protocol_error);
  return;
 }
 dave_on_binary(transport->dave, bytes[2], bytes + 3U, length - 3U);
 voice_sync_ready(transport);
}
