// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "outbound-policy.h"
#include "../internal/source-url.h"
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
static size_t host_from(strview value) {
 if(text_starts_ci(value, "https://")) return 8;
 if(text_starts_ci(value, "http://")) return 7;
 if(value.size >= 2 && value.data[0] == '/' && value.data[1] == '/') return 2;
 return value.size;
}
static size_t authority_end(strview value, size_t start) {
 while(start < value.size && value.data[start] != '/' && value.data[start] != '?' && value.data[start] != '#') ++start;
 return start;
}
static bool has_authority(strview value) {
 const size_t start = host_from(value);
 if(start < 7 || start == value.size) return false;
 const size_t end = authority_end(value, start);
 return end > start && memchr(value.data + start, '@', end - start) == nullptr;
}
bool out_numeric_addr(const webcurl_url *url, webcurl_address *address) {
 if(url->ipv6) {
  struct sockaddr_in6 value = {.sin6_family = AF_INET6, .sin6_port = htons(url->port)};
  if(inet_pton(AF_INET6, url->host, &value.sin6_addr) != 1) return false;
  *address = (webcurl_address){.length = (socklen_t)sizeof(value)};
  memcpy(&address->address, &value, sizeof(value));
  return true;
 }
 struct sockaddr_in value = {.sin_family = AF_INET, .sin_port = htons(url->port)};
 if(inet_pton(AF_INET, url->host, &value.sin_addr) != 1) return false;
 *address = (webcurl_address){.length = (socklen_t)sizeof(value)};
 memcpy(&address->address, &value, sizeof(value));
 return true;
}
static bool finish_url(const webcurl_url *parsed, outbound_url *output) {
 char authority[url_host_max + 8U];
 size_t auth_len;
 if(webcurl_url_authority(parsed, authority, sizeof(authority), &auth_len) != wc_ok) return false;
 const char *scheme = parsed->tls ? "https://" : "http://";
 const size_t scheme_length = strlen(scheme);
 const size_t target_length = strlen(parsed->target);
 const size_t full_length = scheme_length + auth_len + target_length;
 if(full_length > url_max_bytes || !url_escapes_valid(parsed->target, target_length)) return false;
 memcpy(output->value, scheme, scheme_length);
 memcpy(output->value + scheme_length, authority, auth_len);
 memcpy(output->value + scheme_length + auth_len, parsed->target, target_length + 1U);
 output->value_length = full_length;
 const size_t host_length = strlen(parsed->host);
 if(parsed->ipv6) {
  output->host[0] = '[';
  memcpy(output->host + 1U, parsed->host, host_length);
  output->host[host_length + 1U] = ']';
  output->host[host_length + 2U] = '\0';
  output->host_length = host_length + 2U;
 } else {
  memcpy(output->host, parsed->host, host_length + 1U);
  output->host_length = host_length;
 }
 output->port = parsed->port;
 output->https = parsed->tls;
 return true;
}
static void clear_url(outbound_url *value) {
 if(value) {
  value->host[0] = 0;
  value->value_length = value->host_length = value->port = 0;
  value->https = false;
 }
}
static bool url_bytes(strview value) { return url_text_ok(value, false) && url_escapes_valid(value.data, value.size); }
bool out_parse_url(const char *value, size_t length, outbound_url *output) {
 clear_url(output);
 if(!length || length > url_max_bytes) return false;
 const strview input = {value, length};
 if(!url_bytes(input) || !has_authority(input)) return false;
 webcurl_url parsed = {};
 const bool valid = webcurl_url_parse((webcurl_bytes){(const uint8_t *)value, length}, &parsed) && finish_url(&parsed, output);
 if(!valid) clear_url(output);
 return valid;
}
bool resolve_redirect(const char *base, size_t base_length, const char *location, size_t location_len, outbound_url *output) {
 clear_url(output);
 if(!location_len || location_len > url_max_bytes) return false;
 const strview target = {location, location_len};
 if(!url_bytes(target)) return false;
 outbound_url original = {};
 if(!out_parse_url(base, base_length, &original)) return false;
 webcurl_url parsed = {}, resolved = {};
 const bool valid = webcurl_url_parse((webcurl_bytes){(const uint8_t *)original.value, original.value_length}, &parsed) &&
                    url_redirect(&parsed, (webcurl_bytes){(const uint8_t *)location, location_len}, &resolved) && finish_url(&resolved, output);
 if(!valid) clear_url(output);
 return valid;
}
