// SPDX-License-Identifier: Apache-2.0
#include "credentials.h"
#include "json.h"
#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>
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
 if(!gateway_snowflake(credentials->channel_id.data, credentials->channel_id.size, &channel_id) ||
    !endpoint_parse(credentials->endpoint.data, credentials->endpoint.size, &endpoint))
  return false;
 const size_t token_cap = credentials->token.size + 1U;
 const size_t session_capacity = credentials->discord_session.size + 1U;
 stored->auth = malloc(token_cap + session_capacity);
 stored->token_length = (uint16_t)credentials->token.size;
 stored->session_length = (uint16_t)credentials->discord_session.size;
 if(!stored->auth || !ascii_visible(credentials->token.data, credentials->token.size) || !ascii_visible(credentials->discord_session.data, credentials->discord_session.size)) {
  creds_clear(stored);
  return false;
 }
 text_copyz(stored->bot_user_id, credentials->bot_user_id);
 text_copyz(stored->guild_id, credentials->guild_id);
 text_copyz(stored->auth, credentials->token);
 text_copyz(stored->auth + token_cap, credentials->discord_session);
 stored->endpoint = endpoint;
 stored->channel_id = channel_id;
 return true;
}
