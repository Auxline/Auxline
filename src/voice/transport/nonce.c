// SPDX-License-Identifier: Apache-2.0
#include "nonce.h"
#include "crypto.h"
#include "rtp-cipher.h"
#include <stdlib.h>
#include <string.h>
struct VoiceRtpNonceEntry {
 uint8_t fingerprint[fingerprint_bytes];
 uint32_t last;
};
bool nonces_install(rtp_nonces *history, const uint8_t *key, size_t key_length) {
 history->has_active = false;
 history->active_index = 0;
 uint8_t fingerprint[fingerprint_bytes];
 if(!crypto_fingerprint(key, key_length, fingerprint)) return false;
 for(size_t i = 0; i < history->count; ++i) {
  if(memcmp(history->entries[i].fingerprint, fingerprint, sizeof(fingerprint))) continue;
  if(history->entries[i].last == UINT32_MAX) return false;
  history->active_index = i;
  history->has_active = true;
  return true;
 }
 if(history->count == 1024) return false;
 if(history->count == history->capacity) {
  const size_t capacity = history->capacity ? history->capacity * 2U : 4;
  VoiceRtpNonceEntry *entries = realloc(history->entries, capacity * sizeof(*history->entries));
  if(!entries) return false;
  history->entries = entries;
  history->capacity = capacity;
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
bool nonces_ready(const rtp_nonces *history) { return history->has_active && history->entries[history->active_index].last != UINT32_MAX; }
bool nonces_next(rtp_nonces *history, uint32_t *next) {
 if(!nonces_ready(history)) return false;
 *next = ++history->entries[history->active_index].last;
 return true;
}
