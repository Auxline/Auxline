// SPDX-License-Identifier: Apache-2.0
#include "bytes.h"
#include "link.h"
#include "messages.h"
#include "dave/context.h"
#include "gateway/control.h"
#include "crypto.h"
#include "cipher.h"
#include "send.h"
#include "udp.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <yyjson.h>
static bool json_unsigned(const yyjson_val *value, uint64_t maximum, uint64_t *output) {
 if(!yyjson_is_uint(value) || yyjson_get_uint(value) > maximum) return false;
 *output = yyjson_get_uint(value);
 return true;
}
static bool gateway_read_key(const yyjson_val *data, uint8_t *key) {
 const yyjson_val *array = yyjson_obj_get(data, "secret_key");
 if(yyjson_arr_size(array) != crypto_key_bytes) return false;
 yyjson_arr_iter iterator = yyjson_arr_iter_with(array);
 for(size_t i = 0; i < crypto_key_bytes; ++i) {
  uint64_t byte;
  if(!json_unsigned(yyjson_arr_iter_next(&iterator), UINT8_MAX, &byte)) return false;
  key[i] = (uint8_t)byte;
 }
 return true;
}
static yyjson_doc *json_parse_gw(const uint8_t *bytes, size_t length) {
 yyjson_doc *doc = yyjson_read((const char *)bytes, length, 0);
 yyjson_val *root = yyjson_doc_get_root(doc);
 if(yyjson_is_obj(root)) return doc;
 yyjson_doc_free(doc);
 return nullptr;
}
static bool uint_field(const yyjson_val *object, const char *name, uint64_t maximum, uint64_t *output) { return json_unsigned(yyjson_obj_get(object, name), maximum, output); }
void gateway_on_json(voiceconn *transport, const uint8_t *bytes, size_t length) {
 yyjson_doc *document = json_parse_gw(bytes, length);
 if(!document) goto invalid;
 const yyjson_val *root = yyjson_doc_get_root(document);
 uint64_t opcode_value = 0;
 if(!uint_field(root, "op", UINT8_MAX, &opcode_value)) goto invalid;
 const uint8_t opcode = (uint8_t)opcode_value;
 bool sequence_gap = false;
 uint64_t sequence_value = 0;
 const bool sequence_valid = uint_field(root, "seq", UINT16_MAX, &sequence_value);
 const bool sequence_fresh = sequence_valid && seq_observe(&transport->gateway_seq, (uint16_t)sequence_value, &sequence_gap);
 if(sequence_gap || (!sequence_valid && yyjson_obj_get(root, "seq"))) goto invalid;
 const yyjson_val *data = yyjson_obj_get(root, "d");
 switch(opcode) {
 case 8: {
  const int interval = (int)yyjson_get_num(yyjson_obj_get(data, "heartbeat_interval"));
  if(interval <= 0) goto invalid;
  transport->heartbeat_ms = interval;
  transport->nextbeat = monotonic_ns();
  send_heartbeat(transport);
  voice_sync_ready(transport);
  break;
 }
 case 6: {
  uint64_t nonce_value = 0;
  if(!uint_field(data, "t", INT64_MAX, &nonce_value)) goto invalid;
  int64_t rtt_ms = -1;
  if(heartbeat_ack(&transport->beatdog, (int64_t)nonce_value, monotonic_ns(), &rtt_ms)) atomic_store_explicit(&transport->ping_ms, rtt_ms, memory_order_release);
  voice_publish(transport);
  break;
 }
 case 2: {
  if(!transport->gateway_up || transport->heartbeat_ms <= 0 || !transport->dave || transport->protocol_selected || transport->probing || transport->udp != voice_bad_udp)
   goto invalid;
  uint64_t ssrc_value = 0;
  uint64_t port_value = 0;
  const yyjson_val *ip_value = yyjson_obj_get(data, "ip");
  const yyjson_val *modes = yyjson_obj_get(data, "modes");
  if(!uint_field(data, "ssrc", UINT32_MAX, &ssrc_value) || !ssrc_value || !uint_field(data, "port", UINT16_MAX, &port_value) || !port_value || !yyjson_is_str(ip_value) ||
     !yyjson_is_arr(modes))
   goto invalid;
  const char *ip = yyjson_get_str(ip_value);
  const size_t ip_length = yyjson_get_len(ip_value);
  bool aes_advertised = false;
  bool xchacha_offered = false;
  size_t mode_index = 0;
  size_t mode_max = 0;
  const yyjson_val *mode = nullptr;
  yyjson_arr_foreach(modes, mode_index, mode_max, mode) {
   aes_advertised |= yyjson_equals_str(mode, "aead_aes256_gcm_rtpsize");
   xchacha_offered |= yyjson_equals_str(mode, "aead_xchacha20_poly1305_rtpsize");
  }
  const voice_cipher selected_cipher = aes_advertised ? aes256gcm : xchacha_offered ? xchacha20poly1305 : voice_cipher_none;
  if(selected_cipher == voice_cipher_none || !voice_start_udp(transport, ip, ip_length, (int)port_value)) {
   request_retry(transport, retry_udp_link);
   break;
  }
  transport->cipher = selected_cipher;
  transport->ssrc = (uint32_t)ssrc_value;
  dave_audio_ssrc(transport->dave, transport->ssrc);
  discovery_begin(&transport->probetime, monotonic_ns());
  transport->probing = true;
  break;
 }
 case 4: {
  const yyjson_val *mode = yyjson_obj_get(data, "mode");
  uint64_t version_value = 0;
  uint8_t secret[crypto_key_bytes];
  const bool valid_version = uint_field(data, "dave_protocol_version", dave_max_version, &version_value);
  const bool valid_secret = gateway_read_key(data, secret);
  if(!transport->protocol_selected || transport->udp_key_ready || !yyjson_equals_str(mode, cipher_mode(transport->cipher)) || !valid_version || !valid_secret) {
   request_retry(transport, badcrypto);
   break;
  }
  if(!nonces_install(&transport->nonce_history, secret, sizeof(secret))) {
   transport->nonce_unusable = true;
   request_retry(transport, retry_bad_nonce);
   break;
  }
  transport->aead_context = aead_create();
  if(!transport->aead_context || !aead_set_key(transport->aead_context, transport->cipher == xchacha20poly1305, secret, sizeof(secret))) {
   request_retry(transport, badcrypto);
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
  if(!transport->dave || !yyjson_is_arr(user_ids)) goto invalid;
  size_t user_index = 0;
  size_t user_max = 0;
  const yyjson_val *user = nullptr;
  yyjson_arr_foreach(user_ids, user_index, user_max, user) dave_user_joined(transport->dave, yyjson_get_str(user), yyjson_get_len(user));
  voice_sync_ready(transport);
  break;
 }
 case 12: {
  if(sequence_valid && !sequence_fresh) break;
  const yyjson_val *user = yyjson_obj_get(data, "user_id");
  if(yyjson_is_str(user) && yyjson_get_len(user) && transport->speaking && !transport->silence_left && !transport->speaking_pending &&
     atomic_load_explicit(&transport->ready, memory_order_acquire) && dave_send_ready(transport->dave)) {
   transport->speakdirty = true;
   refresh_speaking(transport);
  }
  break;
 }
 case 13: {
  if(sequence_valid && !sequence_fresh) break;
  const yyjson_val *user = yyjson_obj_get(data, "user_id");
  if(!transport->dave) goto invalid;
  dave_user_left(transport->dave, yyjson_get_str(user), yyjson_get_len(user));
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
  const bool version_valid = opcode == 22 || uint_field(data, "protocol_version", dave_max_version, &version);
  const bool epoch_valid = opcode != 24 || (uint_field(data, "epoch", UINT32_MAX, &epoch) && epoch && (has_transition || epoch == 1));
  if(!transport->dave || !transition_valid || !version_valid || !epoch_valid) goto invalid;
  if(opcode == 21) dave_prepare(transport->dave, (int)transition_id, (uint16_t)version);
  else if(opcode == 22) dave_execute(transport->dave, (int)transition_id);
  else prepare_epoch(transport->dave, (int)transition_id, (uint32_t)epoch, (uint16_t)version);
  voice_sync_ready(transport);
  break;
 }
 }
 yyjson_doc_free(document);
 return;
invalid:
 yyjson_doc_free(document);
 request_retry(transport, badproto);
}
void gateway_on_binary(voiceconn *transport, const uint8_t *bytes, size_t length) {
 if(length < 3 || !transport->dave) {
  request_retry(transport, badproto);
  return;
 }
 const uint16_t sequence = read_be16(bytes);
 bool gap = false;
 if(!seq_observe(&transport->gateway_seq, sequence, &gap)) return;
 if(gap) {
  request_retry(transport, badproto);
  return;
 }
 dave_on_binary(transport->dave, bytes[2], bytes + 3U, length - 3U);
 voice_sync_ready(transport);
}
