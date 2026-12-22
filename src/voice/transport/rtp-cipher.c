// SPDX-License-Identifier: Apache-2.0
#include "rtp-cipher.h"
#include "byte-order.h"
bool encrypt_rtp(VoiceAead *context, voice_cipher cipher, uint8_t *packet, size_t message_length, uint32_t nonce_counter, size_t *packet_size) {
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
