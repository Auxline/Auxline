// SPDX-License-Identifier: Apache-2.0
#include "nonce.h"
#include "grow.h"
#include <openssl/sha.h>
#include <stdlib.h>
#include <string.h>
struct VoiceRtpNonceEntry {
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
  VoiceRtpNonceEntry *entries = grow_array(history->entries, &history->capacity, history->count + 1U, 4, SIZE_MAX, sizeof(*entries));
  if(!entries) return false;
  history->entries = entries;
 }
 VoiceRtpNonceEntry *entry = &history->entries[history->count];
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
