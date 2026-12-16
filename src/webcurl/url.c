// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "platform.h"
#include <stdio.h>
#include <string.h>
static bool prefix(webcurl_bytes b, const char *s) {
 size_t n = strlen(s);
 return b.len >= n && ascii_eq(b.data, s, n);
}
static bool visible(webcurl_bytes b) {
 if(!b.data || !b.len) return false;
 for(size_t i = 0; i < b.len; ++i)
  if(b.data[i] <= 32 || b.data[i] >= 127 || b.data[i] == '\\') return false;
 return true;
}
static bool parse_port(const uint8_t *p, size_t n, uint16_t *port) {
 uint64_t x;
 if(n > 5 || !ascii_uint(p, n, 10, UINT16_MAX, &x) || !x) return false;
 *port = (uint16_t)x;
 return true;
}
static void normalize(char *path);
static bool target(webcurl_bytes in, char out[target_max + 1]) {
 size_t n = 0;
 while(n < in.len && in.data[n] != '#') ++n;
 size_t prefix_slash = n == 0 || in.data[0] != '/' ? 1 : 0;
 if(prefix_slash && n && in.data[0] != '?') return false;
 if(n > target_max - prefix_slash) return false;
 if(prefix_slash) out[0] = '/';
 if(n) memcpy(out + prefix_slash, in.data, n);
 out[n + prefix_slash] = 0;
 return true;
}
bool webcurl_url_parse(webcurl_bytes v, webcurl_url *out) {
 if(!visible(v)) return false;
 webcurl_url u = {};
 size_t start;
 if(prefix(v, "https://")) {
  u.tls = true;
  u.port = 443;
  start = 8;
 } else if(prefix(v, "http://")) {
  u.port = 80;
  start = 7;
 } else return false;
 size_t end = start;
 while(end < v.len && v.data[end] != '/' && v.data[end] != '?' && v.data[end] != '#') ++end;
 if(end == start) return false;
 size_t host_start = start, host_end = end, port_start = end;
 if(v.data[start] == '[') {
  u.ipv6 = true;
  host_start = start + 1;
  host_end = host_start;
  while(host_end < end && v.data[host_end] != ']') ++host_end;
  if(host_end == end || host_end == host_start) return false;
  if(host_end + 1 < end) {
   if(v.data[host_end + 1] != ':') return false;
   port_start = host_end + 2;
   if(port_start == end) return false;
  }
 } else {
  for(size_t i = start; i < end; ++i)
   if(v.data[i] == ':') {
    host_end = i;
    port_start = i + 1;
    if(port_start == end) return false;
    break;
   }
 }
 size_t host_len = host_end - host_start;
 if(!host_len || host_len > url_host_max) return false;
 for(size_t i = 0; i < host_len; ++i) u.host[i] = (char)ascii_lower(v.data[host_start + i]);
 if(u.ipv6) {
  struct in6_addr raw;
  if(inet_pton(AF_INET6, u.host, &raw) != 1 || !inet_ntop(AF_INET6, &raw, u.host, sizeof(u.host))) return false;
 } else if(!ascii_hostname(v.data + host_start, host_len)) return false;
 if(port_start < end && !parse_port(v.data + port_start, end - port_start, &u.port)) return false;
 if(!target((webcurl_bytes){v.data + end, v.len - end}, u.target)) return false;
 normalize(u.target);
 *out = u;
 return true;
}
webcurl_result webcurl_url_authority(const webcurl_url *u, char *out, size_t cap, size_t *written) {
 *written = 0;
 if(!u->port || !u->host[0]) return wc_invalid;
 bool port = u->port != (u->tls ? 443 : 80);
 int n;
 if(u->ipv6) n = port ? snprintf(out, cap, "[%s]:%u", u->host, (unsigned)u->port) : snprintf(out, cap, "[%s]", u->host);
 else n = port ? snprintf(out, cap, "%s:%u", u->host, (unsigned)u->port) : snprintf(out, cap, "%s", u->host);
 if(n < 0 || (size_t)n >= cap) return wc_limit;
 *written = (size_t)n;
 return wc_ok;
}
static void normalize(char *path) {
 size_t end = strcspn(path, "?");
 size_t in = 1, out = 1;
 while(in < end) {
  size_t stop = in;
  while(stop < end && path[stop] != '/') ++stop;
  size_t n = stop - in;
  if(n == 1 && path[in] == '.') {
   if(stop == end && out > 1 && path[out - 1] != '/') path[out++] = '/';
  } else if(n == 2 && path[in] == '.' && path[in + 1] == '.') {
   if(out > 1 && path[out - 1] == '/') --out;
   while(out > 1 && path[out - 1] != '/') --out;
  } else {
   memmove(path + out, path + in, n);
   out += n;
   if(stop < end) path[out++] = '/';
  }
  in = stop < end ? stop + 1 : stop;
 }
 memmove(path + out, path + end, strlen(path + end) + 1);
}
bool url_redirect(const webcurl_url *base, webcurl_bytes loc, webcurl_url *out) {
 if(!visible(loc)) return false;
 if(prefix(loc, "https://") || prefix(loc, "http://")) return webcurl_url_parse(loc, out);
 if(loc.len >= 2 && loc.data[0] == '/' && loc.data[1] == '/') {
  uint8_t raw[target_max + url_host_max + 32];
  const char *scheme = base->tls ? "https:" : "http:";
  size_t n = strlen(scheme);
  if(loc.len > sizeof(raw) - n) return false;
  memcpy(raw, scheme, n);
  memcpy(raw + n, loc.data, loc.len);
  return webcurl_url_parse((webcurl_bytes){raw, n + loc.len}, out);
 }
 webcurl_url u = *base;
 size_t n = 0;
 while(n < loc.len && loc.data[n] != '#') ++n;
 if(!n) {
  *out = u;
  return true;
 }
 if(loc.data[0] == '/') {
  if(!target(loc, u.target)) return false;
 } else {
  size_t path_len = strcspn(base->target, "?");
  size_t pos = path_len;
  if(loc.data[0] != '?') {
   for(size_t i = 0; i < n && loc.data[i] != '/' && loc.data[i] != '?'; ++i)
    if(loc.data[i] == ':') return false;
   while(pos && base->target[pos - 1] != '/') --pos;
  }
  if(n > target_max - pos) return false;
  memcpy(u.target + pos, loc.data, n);
  u.target[pos + n] = 0;
 }
 if(loc.data[0] != '?') normalize(u.target);
 *out = u;
 return true;
}
webcurl_result webcurl_url_resolve(const webcurl_url *u, address_policy policy, webcurl_address *out, size_t cap, size_t *count) {
 *count = 0;
 if(!u->port || !u->host[0]) return wc_invalid;
 char port[6];
 int n = snprintf(port, sizeof(port), "%u", (unsigned)u->port);
 if(n < 0 || (size_t)n >= sizeof(port)) return wc_invalid;
 struct addrinfo hint = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM, .ai_protocol = IPPROTO_TCP, .ai_flags = AI_NUMERICSERV};
 if(u->ipv6) hint.ai_flags |= AI_NUMERICHOST;
 struct addrinfo *addresses = nullptr;
 if(getaddrinfo(u->host, port, &hint, &addresses)) return wc_io_error;
 for(struct addrinfo *a = addresses; a && *count < cap; a = a->ai_next) {
  if(!a->ai_addr || (a->ai_family != AF_INET && a->ai_family != AF_INET6) || a->ai_addrlen > sizeof(struct sockaddr_storage)) continue;
  webcurl_address addr = {.length = (socklen_t)a->ai_addrlen};
  memcpy(&addr.address, a->ai_addr, a->ai_addrlen);
  if(!policy || policy(u, &addr)) out[(*count)++] = addr;
 }
 freeaddrinfo(addresses);
 return *count ? wc_ok : wc_invalid;
}
