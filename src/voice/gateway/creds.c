// SPDX-License-Identifier: Apache-2.0
#include "creds.h"
#include "ascii.h"
#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>
bool endpoint_parse(const char *text, size_t text_length, gateway_endpoint *endpoint) {
 if(text_length >= 6 && !memcmp(text, "wss://", 6)) {
  text += 6;
  text_length -= 6;
 }
 if(!text_length) return false;
 const char *path = memchr(text, '/', text_length);
 size_t path_length = 1;
 if(path) {
  const size_t auth_len = (size_t)(path - text);
  path_length = text_length - auth_len;
  if(path_length > 21) return false;
  for(size_t i = 1; i < path_length; ++i)
   if(path[i] < '0' || path[i] > '9') return false;
  text_length = auth_len;
 } else {
  path = "/";
 }
 size_t host_length = text_length;
 uint64_t port = 443;
 const char *colon = memrchr(text, ':', text_length);
 if(colon) {
  host_length = (size_t)(colon - text);
  if(!ascii_uint(colon + 1, text_length - host_length - 1, 10, UINT16_MAX, &port) || !port) return false;
 }
 if(!host_length || host_length > 251UL - 1U) return false;
 if(text[host_length - 1] == '.') --host_length;
 if(!host_length || !ascii_hostname(text, host_length)) return false;
 *endpoint = (typeof(*endpoint)){.host_length = host_length, .target_length = path_length + sizeof("?v=8") - 1U, .port = (int)port};
 memcpy(endpoint->host, text, host_length);
 memcpy(endpoint->target, path, path_length);
 memcpy(endpoint->target + path_length, "?v=8", sizeof("?v=8"));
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
 if(!ascii_uint(credentials->channel_id.data, credentials->channel_id.size, 10, UINT64_MAX, &channel_id) ||
    !endpoint_parse(credentials->endpoint.data, credentials->endpoint.size, &endpoint))
  return false;
 const size_t token_cap = credentials->token.size + 1U;
 const size_t session_capacity = credentials->discord_session.size + 1U;
 stored->auth = malloc(token_cap + session_capacity);
 stored->token_length = (uint16_t)credentials->token.size;
 stored->session_length = (uint16_t)credentials->discord_session.size;
 if(!stored->auth) return false;
 text_copyz(stored->bot_user_id, credentials->bot_user_id);
 text_copyz(stored->guild_id, credentials->guild_id);
 text_copyz(stored->auth, credentials->token);
 text_copyz(stored->auth + token_cap, credentials->discord_session);
 stored->endpoint = endpoint;
 stored->channel_id = channel_id;
 return true;
}
