// SPDX-License-Identifier: Apache-2.0
#include "credentials.h"
#include "json.h"
#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>
static bool copy_view(char *destination, size_t capacity, strview value) {
 if(value.size >= capacity) return false;
 for(size_t index = 0; index < value.size; ++index) {
  const unsigned char byte = (unsigned char)value.data[index];
  if(byte < 0x21 || byte > 0x7e) return false;
 }
 if(value.size) memcpy(destination, value.data, value.size);
 destination[value.size] = '\0';
 return true;
}
void creds_clear(gateway_creds *stored) {
 stored->bot_user_id[0] = '\0';
 stored->guild_id[0] = '\0';
 if(stored->auth) {
  OPENSSL_cleanse(stored->auth, (size_t)stored->token_length + stored->session_length + 2U);
  free(stored->auth);
  stored->auth = nullptr;
 }
 stored->token_length = 0;
 stored->session_length = 0;
 stored->endpoint = (gateway_endpoint){};
 stored->channel_id = 0;
}
bool creds_copy(gateway_creds *stored, const voice_creds *credentials) {
 uint64_t channel_id = 0;
 gateway_endpoint endpoint = {};
 if(!gateway_snowflake(credentials->bot_user_id.data, credentials->bot_user_id.size, nullptr) ||
    !gateway_snowflake(credentials->guild_id.data, credentials->guild_id.size, nullptr) ||
    !gateway_snowflake(credentials->channel_id.data, credentials->channel_id.size, &channel_id) || !credentials->token.size || credentials->token.size > 4096 ||
    !credentials->discord_session.size || credentials->discord_session.size > 512 || !endpoint_parse(credentials->endpoint.data, credentials->endpoint.size, &endpoint))
  return false;
 if(!copy_view(stored->bot_user_id, sizeof(stored->bot_user_id), credentials->bot_user_id) || !copy_view(stored->guild_id, sizeof(stored->guild_id), credentials->guild_id)) {
  creds_clear(stored);
  return false;
 }
 const size_t token_cap = credentials->token.size + 1U;
 const size_t session_capacity = credentials->discord_session.size + 1U;
 stored->auth = malloc(token_cap + session_capacity);
 stored->token_length = (uint16_t)credentials->token.size;
 stored->session_length = (uint16_t)credentials->discord_session.size;
 if(!stored->auth || !copy_view(stored->auth, token_cap, credentials->token) || !copy_view(stored->auth + token_cap, session_capacity, credentials->discord_session)) {
  creds_clear(stored);
  return false;
 }
 stored->endpoint = endpoint;
 stored->channel_id = channel_id;
 return true;
}
