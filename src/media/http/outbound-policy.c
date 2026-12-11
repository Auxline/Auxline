// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "byte-order.h"
#include "outbound-policy.h"
#include "../internal/source-url.h"
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
typedef struct out_ipv4_rule {
 uint32_t network;
 uint8_t length;
 bool global;
} out_ipv4_rule;
static const out_ipv4_rule ipv4_rules[] = {{0x00000000, 8, false},  {0x0a000000, 8, false},  {0x64400000, 10, false}, {0x7f000000, 8, false},  {0xa9fe0000, 16, false},
                                           {0xac100000, 12, false}, {0xc0000000, 24, false}, {0xc0000009, 32, true},  {0xc000000a, 32, true},  {0xc0000200, 24, false},
                                           {0xc01fc400, 24, true},  {0xc034c100, 24, true},  {0xc0586300, 24, false}, {0xc0a80000, 16, false}, {0xc0af3000, 24, true},
                                           {0xc6120000, 15, false}, {0xc6336400, 24, false}, {0xcb007100, 24, false}, {0xe0000000, 4, false},  {0xf0000000, 4, false}};
static bool view_starts_with(strview value, strview prefix) { return value.size >= prefix.size && ascii_eq(value.data, prefix.data, prefix.size); }
static size_t host_from(strview value) {
 if(view_starts_with(value, (strview){"https://", 8})) return 8;
 if(view_starts_with(value, (strview){"http://", 7})) return 7;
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
static bool has_zone_id(strview value) {
 const size_t start = host_from(value);
 if(start == value.size) return false;
 const size_t end = authority_end(value, start);
 const char *opening = memchr(value.data + start, '[', end - start);
 if(!opening) return false;
 const char *closing = memchr(opening + 1, ']', (size_t)(value.data + end - opening - 1));
 return closing && memchr(opening, '%', (size_t)(closing - opening));
}
static bool raw_host(strview value, strview *host) {
 const size_t start = host_from(value);
 if(start == value.size) return false;
 const size_t end = authority_end(value, start);
 strview authority = {value.data + start, end - start};
 if(!authority.size || memchr(authority.data, '@', authority.size)) return false;
 if(authority.data[0] == '[') {
  size_t closing = 1;
  while(closing < authority.size && authority.data[closing] != ']') ++closing;
  if(closing == authority.size || closing == 1) return false;
  const strview suffix = {authority.data + closing + 1, authority.size - closing - 1};
  if(suffix.size) {
   if(suffix.data[0] != ':' || suffix.size == 1) return false;
   for(size_t index = 1; index < suffix.size; ++index)
    if(suffix.data[index] < '0' || suffix.data[index] > '9') return false;
  }
  *host = (strview){authority.data + 1, closing - 1};
  return true;
 }
 const char *separator = memchr(authority.data, ':', authority.size);
 const size_t colon = separator ? (size_t)(separator - authority.data) : authority.size;
 if(separator) {
  if(colon + 1 == authority.size) return false;
  for(const char *p = separator + 1; p < authority.data + authority.size; ++p)
   if(!ascii_digit((unsigned char)*p)) return false;
 }
 *host = (strview){authority.data, colon};
 return host->size != 0;
}
static bool canonical_ip_host(strview host) {
 if(!host.size || host.size >= INET6_ADDRSTRLEN) return false;
 char text[INET6_ADDRSTRLEN];
 memcpy(text, host.data, host.size);
 text[host.size] = '\0';
 struct in_addr ipv4;
 struct in6_addr ipv6;
 return inet_pton(AF_INET, text, &ipv4) == 1 || inet_pton(AF_INET6, text, &ipv6) == 1;
}
static bool ip_host(strview host) {
 if(!host.size || memchr(host.data, '%', host.size)) return true;
 if(host.size >= 256) return false;
 char text[256];
 memcpy(text, host.data, host.size);
 text[host.size] = '\0';
 struct in_addr ipv4;
 struct in6_addr ipv6;
 if(inet_pton(AF_INET, text, &ipv4) == 1 || inet_pton(AF_INET6, text, &ipv6) == 1) return true;
 if(strspn(text, "0123456789.") == host.size) return true;
 const struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_flags = AI_NUMERICHOST};
 struct addrinfo *addresses = nullptr;
 const int result = getaddrinfo(text, nullptr, &hints, &addresses);
 if(addresses) freeaddrinfo(addresses);
 return result == 0;
}
static bool numeric_host_ok(strview value) {
 strview host;
 if(!raw_host(value, &host)) return false;
 return canonical_ip_host(host) || !ip_host(host);
}
static bool ipv4_public(uint32_t address) {
 bool global = true;
 uint8_t longest = 0;
 for(size_t index = 0; index < _Countof(ipv4_rules); ++index) {
  const out_ipv4_rule *rule = &ipv4_rules[index];
  if(rule->length > longest && (address & UINT32_C(0xffffffff) << (32U - rule->length)) == rule->network) {
   longest = rule->length;
   global = rule->global;
  }
 }
 return global;
}
static bool ipv6_public(const uint8_t address[16]) {
 if(memcmp(address, (const uint8_t[12]){[10] = 0xff, [11] = 0xff}, 12) && memcmp(address, (const uint8_t[12]){0x00, 0x64, 0xff, 0x9b}, 12)) return false;
 return ipv4_public(read_be32(address + 12));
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
bool out_addr_allowed(const struct sockaddr *address, size_t length, uint16_t port) {
 if(address->sa_family == AF_INET) {
  if(length < sizeof(struct sockaddr_in)) return false;
  const struct sockaddr_in *ipv4 = (const struct sockaddr_in *)address;
  return port != 0 && ipv4->sin_port == htons(port) && ipv4_public(ntohl(ipv4->sin_addr.s_addr));
 }
 if(address->sa_family == AF_INET6) {
  if(length < sizeof(struct sockaddr_in6)) return false;
  const struct sockaddr_in6 *ipv6 = (const struct sockaddr_in6 *)address;
  if(!port || ipv6->sin6_port != htons(port) || ipv6->sin6_scope_id) return false;
  return ipv6_public(ipv6->sin6_addr.s6_addr);
 }
 return false;
}
static bool finish_url(const webcurl_url *parsed, outbound_url *output) {
 char authority[url_host_max + 8U];
 size_t auth_len;
 if(webcurl_url_authority(parsed, authority, sizeof(authority), &auth_len) != wc_ok) return false;
 const char *scheme = parsed->tls ? "https://" : "http://";
 const size_t scheme_length = strlen(scheme);
 const size_t target_length = strlen(parsed->target);
 size_t full_length;
 if(ckd_add(&full_length, scheme_length, auth_len) || ckd_add(&full_length, full_length, target_length) || full_length > url_max_bytes ||
    !url_escapes_valid(parsed->target, target_length))
  return false;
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
static bool url_bytes(strview value) {
 if(memchr(value.data, '#', value.size) || memchr(value.data, '\\', value.size) || has_zone_id(value) || !url_escapes_valid(value.data, value.size)) return false;
 for(size_t i = 0; i < value.size; ++i) {
  const unsigned char c = (unsigned char)value.data[i];
  if(c <= 32 || c == 127) return false;
 }
 return true;
}
bool out_parse_url(const char *value, size_t length, outbound_url *output) {
 clear_url(output);
 if(!value || !length || length > url_max_bytes) return false;
 const strview input = {value, length};
 if(!url_bytes(input) || !has_authority(input) || !numeric_host_ok(input)) return false;
 webcurl_url parsed = {};
 const bool valid = webcurl_url_parse((webcurl_bytes){(const uint8_t *)value, length}, &parsed) && finish_url(&parsed, output);
 if(!valid) clear_url(output);
 return valid;
}
bool resolve_redirect(const char *base, size_t base_length, const char *location, size_t location_len, outbound_url *output) {
 clear_url(output);
 if(!base || !location || !base_length || !location_len || location_len > url_max_bytes) return false;
 const strview target = {location, location_len};
 if(!url_bytes(target) || (host_from(target) != target.size && !numeric_host_ok(target))) return false;
 outbound_url original = {};
 if(!out_parse_url(base, base_length, &original)) return false;
 webcurl_url parsed = {}, resolved = {};
 const bool valid = webcurl_url_parse((webcurl_bytes){(const uint8_t *)original.value, original.value_length}, &parsed) &&
                    url_redirect(&parsed, (webcurl_bytes){(const uint8_t *)location, location_len}, &resolved) && (!original.https || resolved.tls) &&
                    finish_url(&resolved, output);
 if(!valid) clear_url(output);
 return valid;
}
