// SPDX-License-Identifier: Apache-2.0
#include "cipher.h"
#include "bytes.h"
#include "grow.h"
#include <openssl/sha.h>
#include <stdlib.h>
#include <string.h>
struct rtpnonce {
 uint8_t fingerprint[SHA256_DIGEST_LENGTH];
 uint32_t last;
};
bool nonces_install(rtp_nonces *history, const uint8_t *key, size_t key_length) {
 nonces_disable(history);
 uint8_t fingerprint[SHA256_DIGEST_LENGTH];
 SHA256(key, key_length, fingerprint);
 for(size_t i = 0; i < history->count; ++i) {
  if(memcmp(history->entries[i].fingerprint, fingerprint, sizeof(fingerprint))) continue;
  if(history->entries[i].last == UINT32_MAX) return false;
  history->active_index = i;
  history->has_active = true;
  return true;
 }
 if(history->count == history->capacity) {
  rtpnonce *entries = grow_array(history->entries, &history->capacity, history->count + 1U, 4, SIZE_MAX, sizeof(*entries));
  if(!entries) return false;
  history->entries = entries;
 }
 rtpnonce *entry = &history->entries[history->count];
 memcpy(entry->fingerprint, fingerprint, sizeof(fingerprint));
 entry->last = 0;
 history->active_index = history->count++;
 history->has_active = true;
 return true;
}
void nonces_free(rtp_nonces *history) {
 free(history->entries);
 *history = (rtp_nonces){};
}
void nonces_disable(rtp_nonces *history) {
 history->active_index = 0;
 history->has_active = false;
}
bool nonces_next(rtp_nonces *history, uint32_t *next) {
 if(!history->has_active || history->entries[history->active_index].last == UINT32_MAX) return false;
 *next = ++history->entries[history->active_index].last;
 return true;
}
bool encrypt_rtp(voiceaead *context, voice_cipher cipher, uint8_t *packet, size_t message_length, uint32_t nonce_counter, size_t *packet_size) {
 uint8_t nonce[24] = {};
 write_be32(nonce, nonce_counter);
 uint8_t *ciphertext = packet + rtp_header_bytes;
 size_t ciphertext_size;
 if(!aead_encrypt(context, ciphertext, message_length + 16UL, &ciphertext_size, ciphertext, message_length, packet, rtp_header_bytes, nonce, cipher == aes256gcm ? 12 : 24))
  return false;
 write_be32(ciphertext + ciphertext_size, nonce_counter);
 *packet_size = rtp_header_bytes + ciphertext_size + sizeof(uint32_t);
 return true;
}
