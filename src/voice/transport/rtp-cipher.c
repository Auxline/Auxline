// SPDX-License-Identifier: Apache-2.0
#include "rtp-cipher.h"
#include "byte-order.h"
voice_cipher pick_cipher(bool aes_advertised, bool xchacha_offered, bool aes_available) {
 if(aes_advertised && aes_available) return aes256gcm;
 if(xchacha_offered) return xchacha20poly1305;
 return voice_cipher_none;
}
static size_t voice_nonce_bytes(voice_cipher cipher) {
 switch(cipher) {
 case aes256gcm: return 12;
 case xchacha20poly1305: return 24;
 case voice_cipher_none:
 default: return 0;
 }
}
bool encrypt_rtp(VoiceAead *context, voice_cipher cipher, uint8_t *packet, size_t message_length, uint32_t nonce_counter, size_t *packet_size) {
 uint8_t nonce[24] = {};
 write_be32(nonce, nonce_counter);
 uint8_t *ciphertext = packet + rtp_header_bytes;
 size_t ciphertext_size;
 if(!aead_encrypt(context, ciphertext, message_length + 16UL, &ciphertext_size, ciphertext, message_length, packet, rtp_header_bytes, nonce, voice_nonce_bytes(cipher)))
  return false;
 write_be32(ciphertext + ciphertext_size, nonce_counter);
 *packet_size = rtp_header_bytes + ciphertext_size + sizeof(uint32_t);
 return true;
}
