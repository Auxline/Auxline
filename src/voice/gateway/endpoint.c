// SPDX-License-Identifier: Apache-2.0
#include "endpoint.h"
#include "ascii.h"
#include <string.h>
static bool discord_domain_ok(const char *host, size_t length) {
 static constexpr char suffix[] = ".discord.media";
 if(length == sizeof("discord.media") - 1 && !memcmp(host, "discord.media", sizeof("discord.media") - 1)) return true;
 return length > sizeof(suffix) - 1 && memcmp(host + length - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1) == 0;
}
bool endpoint_parse(const char *text, size_t text_length, gateway_endpoint *endpoint) {
 if(!text_length || text_length > 512) return false;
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
 char normalized[251] = {};
 for(size_t i = 0; i < host_length; ++i) normalized[i] = (char)ascii_lower((unsigned char)text[i]);
 if(!discord_domain_ok(normalized, host_length)) return false;
 *endpoint = (typeof(*endpoint)){.host_length = host_length, .target_length = path_length + sizeof("?v=8") - 1U, .port = (int)port};
 memcpy(endpoint->host, normalized, host_length);
 memcpy(endpoint->target, path, path_length);
 memcpy(endpoint->target + path_length, "?v=8", sizeof("?v=8"));
 return true;
}
