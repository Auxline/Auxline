// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "utf8.h"
#include "payload.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
typedef struct payload_writer {
 uint8_t *output;
 size_t capacity;
 size_t length;
} payload_writer;
static void payload_append(payload_writer *writer, const void *data, size_t length) {
 if(writer->length + length <= writer->capacity) memcpy(writer->output + writer->length, data, length);
 writer->length += length;
}
static void payload_literal(payload_writer *writer, const char *literal) { payload_append(writer, literal, strlen(literal)); }
static void write_json_string(payload_writer *writer, const char *value, size_t length) {
 static constexpr char hex[] = "0123456789abcdef";
 payload_literal(writer, "\"");
 for(size_t index = 0; index < length; ++index) {
  const unsigned char character = (unsigned char)value[index];
  if(character == '"' || character == '\\') {
   payload_append(writer, (const char[]){'\\', (char)character}, 2);
  } else if(character < 0x20) {
   payload_append(writer, (const char[]){'\\', 'u', '0', '0', hex[character >> 4], hex[character & 0x0f]}, 6);
  } else {
   payload_append(writer, &character, 1);
  }
 }
 payload_literal(writer, "\"");
}
static bool payload_ipv4_ok(const char *address, size_t length) {
 if(length < 7 || length > 15) return false;
 unsigned segments = 0;
 unsigned digits = 0;
 unsigned value = 0;
 for(size_t index = 0; index < length; ++index) {
  const unsigned char character = (unsigned char)address[index];
  if(ascii_digit(character)) {
   if(++digits > 3) return false;
   value = value * 10 + (unsigned)(character - '0');
   if(value > 255) return false;
  } else if(character == '.') {
   if(!digits || ++segments > 3) return false;
   digits = 0;
   value = 0;
  } else {
   return false;
  }
 }
 return segments == 3 && digits != 0;
}
static bool payload_valid_text(const char *value, size_t length) { return length == 0 || (!memchr(value, '\0', length) && utf8_valid(value, length)); }
static payload_status copy_payload(uint8_t *output, size_t capacity, size_t *length, const char *text, size_t size, int written) {
 if(written <= 0 || (size_t)written >= size) return payload_invalid_in;
 *length = (size_t)written;
 if(capacity < *length) return payload_too_small;
 memcpy(output, text, *length);
 return payload_ok;
}
payload_status payload_heartbeat(int64_t nonce, int sequence, uint8_t *output, size_t output_capacity, size_t *output_length) {
 char text[88];
 const int written = snprintf(text, sizeof(text), "{\"d\":{\"seq_ack\":%d,\"t\":%" PRId64 "},\"op\":3}", sequence, nonce);
 return copy_payload(output, output_capacity, output_length, text, sizeof(text), written);
}
payload_status payload_speaking(bool speaking, uint32_t ssrc, uint8_t *output, size_t output_capacity, size_t *output_length) {
 char text[64];
 const int written = snprintf(text, sizeof(text), "{\"d\":{\"delay\":0,\"speaking\":%d,\"ssrc\":%" PRIu32 "},\"op\":5}", (int)speaking, ssrc);
 return copy_payload(output, output_capacity, output_length, text, sizeof(text), written);
}
payload_status payload_select_udp(const char *address, size_t address_length, uint16_t port, bool aes, uint8_t *output, size_t output_capacity, size_t *output_length) {
 if(!payload_ipv4_ok(address, address_length)) return payload_invalid_in;
 const char *mode = aes ? "aead_aes256_gcm_rtpsize" : "aead_xchacha20_poly1305_rtpsize";
 char text[160];
 const int written = snprintf(text, sizeof(text), "{\"d\":{\"data\":{\"address\":\"%.*s\",\"mode\":\"%s\",\"port\":%u},\"protocol\":\"udp\"},\"op\":1}", (int)address_length,
                              address, mode, (unsigned)port);
 return copy_payload(output, output_capacity, output_length, text, sizeof(text), written);
}
payload_status payload_identify(const char *guild, size_t guild_length, const char *user, size_t user_length, const char *session, size_t session_length, const char *token,
                                size_t token_length, uint16_t version, uint8_t *output, size_t output_capacity, size_t *output_length) {
 if(!payload_valid_text(guild, guild_length) || !payload_valid_text(user, user_length) || !payload_valid_text(session, session_length) || !payload_valid_text(token, token_length))
  return payload_invalid_in;
 payload_writer writer = {output, output_capacity, 0};
 char version_text[8];
 const char *const labels[] = {",\"server_id\":", ",\"session_id\":", ",\"token\":", ",\"user_id\":"};
 const char *const values[] = {guild, session, token, user};
 const size_t sizes[] = {guild_length, session_length, token_length, user_length};
 payload_literal(&writer, "{\"d\":{\"max_dave_protocol_version\":");
 payload_append(&writer, version_text, (size_t)snprintf(version_text, sizeof(version_text), "%u", (unsigned)version));
 for(size_t i = 0; i < _Countof(labels); ++i) {
  payload_literal(&writer, labels[i]);
  write_json_string(&writer, values[i], sizes[i]);
 }
 payload_literal(&writer, "},\"op\":0}");
 *output_length = writer.length;
 return writer.length > writer.capacity ? payload_too_small : payload_ok;
}
