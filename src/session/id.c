// SPDX-License-Identifier: Apache-2.0
#include "id.h"
#include <openssl/rand.h>
#include <stddef.h>
bool session_id_valid(const char *input, size_t input_size) {
 if(input_size != session_id_len) return false;
 for(size_t index = 0; index < input_size; ++index) {
  const char value = input[index];
  if(!((value >= '0' && value <= '9') || (value >= 'a' && value <= 'f'))) return false;
 }
 return true;
}
bool new_session_id(char *output) {
 static const char hex[] = "0123456789abcdef";
 unsigned char bytes[session_id_len / 2U];
 if(RAND_bytes(bytes, (int)sizeof(bytes)) != 1) return false;
 for(size_t index = 0; index < sizeof(bytes); ++index) {
  output[index * 2] = hex[bytes[index] >> 4];
  output[index * 2 + 1] = hex[bytes[index] & 0x0f];
 }
 return true;
}
