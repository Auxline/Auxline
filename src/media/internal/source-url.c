// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "source-url.h"
#include "utf8.h"
#include "webcurl.h"
#include <stdint.h>
#include <string.h>
bool source_id_valid(const char *value, size_t length) {
 if(!length || length > ref_max_bytes || !utf8_text(value, length, 0)) return false;
 for(size_t index = 0; index < length; ++index)
  if(value[index] != ' ') return true;
 return false;
}
bool url_escapes_valid(const char *value, size_t length) {
 for(size_t index = 0; index < length; ++index) {
  if(value[index] != '%') continue;
  if(length - index < 3) return false;
  if(ascii_hex((unsigned char)value[index + 1]) < 0 || ascii_hex((unsigned char)value[index + 2]) < 0) return false;
  index += 2;
 }
 return true;
}
static unsigned char url_percent_byte(strview value, size_t offset) {
 const unsigned high = (unsigned)ascii_hex((unsigned char)value.data[offset + 1]);
 const unsigned low = (unsigned)ascii_hex((unsigned char)value.data[offset + 2]);
 return (unsigned char)((high << 4) | low);
}
static bool url_has_control(strview value) {
 for(size_t index = 0; index + 2 < value.size; ++index) {
  if(value.data[index] != '%') continue;
  const unsigned char first = url_percent_byte(value, index);
  if(first <= 0x1f || first == 0x7f) return true;
  if(index + 5 >= value.size || value.data[index + 3] != '%') continue;
  const unsigned char second = url_percent_byte(value, index + 3);
  uint32_t codepoint = 0;
  if(first == 0xc2 && second >= 0x80 && second <= 0x9f) codepoint = second;
  else if(first == 0xd8 && second == 0x9c) codepoint = 0x061c;
  else if(first == 0xe2 && (second == 0x80 || second == 0x81) && index + 8 < value.size && value.data[index + 6] == '%') {
   const unsigned char third = url_percent_byte(value, index + 6);
   if(third >= 0x80 && third <= 0xbf) codepoint = 0x2000U + ((uint32_t)(second & 0x3fU) << 6) + (uint32_t)(third & 0x3fU);
  }
  if(codepoint && utf8_control(codepoint)) return true;
 }
 return false;
}
static bool url_syntax_valid(const char *value, size_t length, size_t max_bytes) {
 if(!length || length > max_bytes || memchr(value, '#', length) || memchr(value, '\\', length) || !url_escapes_valid(value, length) || !utf8_text(value, length, 2 | 1))
  return false;
 const strview reference = {value, length};
 if(url_has_control(reference)) return false;
 static const char allowed[] = "-._~:/?@!$&'()*+,;=%[]";
 for(size_t index = 0; index < length; ++index) {
  const unsigned char character = (unsigned char)value[index];
  if(character <= 32 || character == 127) return false;
  if(character < 0x80 && !(ascii_alnum(character) || strchr(allowed, (int)character))) return false;
 }
 return true;
}
static bool url_has_scheme(strview value, size_t *colon_position) {
 for(size_t i = 0; i < value.size; ++i) {
  if(value.data[i] == '/' || value.data[i] == '?') break;
  if(value.data[i] == ':') {
   *colon_position = i;
   return true;
  }
 }
 return false;
}
bool url_http_authority(const char *value, size_t length, bool *https, uint16_t *port) {
 if(!length || memchr(value, '\0', length)) return false;
 size_t colon;
 if(!url_has_scheme((strview){value, length}, &colon) || length - colon < 3 || value[colon + 1U] != '/' || value[colon + 2U] != '/') return false;
 size_t end = colon + 3U;
 while(end < length && value[end] != '/' && value[end] != '?' && value[end] != '#') ++end;
 webcurl_url parsed = {};
 const bool valid = webcurl_url_parse((webcurl_bytes){(const uint8_t *)value, end}, &parsed);
 if(valid) {
  *https = parsed.tls;
  *port = parsed.port;
 }
 return valid;
}
source_url_status url_check_limit(const char *value, size_t length, size_t max_bytes) {
 if(!url_syntax_valid(value, length, max_bytes)) return url_bad_ref;
 const strview reference = {value, length};
 size_t colon = 0;
 const bool has_scheme = url_has_scheme(reference, &colon);
 const bool network_path = length >= 2 && value[0] == '/' && value[1] == '/';
 if(!has_scheme && !network_path) return source_url_ok;
 bool https;
 uint16_t port;
 bool valid;
 if(network_path) {
  size_t end = 2;
  while(end < length && value[end] != '/' && value[end] != '?' && value[end] != '#') ++end;
  char absolute[8192 + 6];
  memcpy(absolute, "https:", 6);
  memcpy(absolute + 6, value, end);
  valid = url_http_authority(absolute, end + 6, &https, &port) && (port == 80 || port == 443);
 } else {
  if((!text_equal_ci((strview){value, colon}, text_from("http")) && !text_equal_ci((strview){value, colon}, text_from("https"))) || length - colon < 3 || value[colon + 1] != '/' ||
     value[colon + 2] != '/')
   return url_bad_ref;
  valid = url_http_authority(value, length, &https, &port) && port == (https ? 443 : 80);
 }
 return valid ? source_url_ok : url_bad_host;
}
source_url_status srcurl_check_ref(const char *value, size_t length) { return url_check_limit(value, length, ref_max_bytes); }
static size_t url_prefix(strview url) {
 if(text_starts_ci(url, "https://")) return 8;
 return text_starts_ci(url, "http://") ? 7 : 0;
}
bool url_has_authority(const char *value, size_t length) {
 if(memchr(value, '\0', length)) return false;
 const size_t prefix_length = url_prefix((strview){value, length});
 if(!prefix_length) return false;
 size_t authority_end = prefix_length;
 while(authority_end < length && value[authority_end] != '/' && value[authority_end] != '?' && value[authority_end] != '#') ++authority_end;
 return authority_end > prefix_length && memchr(value + prefix_length, '@', authority_end - prefix_length) == nullptr;
}
bool srcurl_matches_domain(const char *host, size_t host_length, const char *domain, size_t domain_length) {
 if(host_length < domain_length || (host_length > domain_length && host[host_length - domain_length - 1] != '.')) return false;
 return text_equal_ci((strview){host + host_length - domain_length, domain_length}, (strview){domain, domain_length});
}
bool url_catalog_path(const char *input, size_t input_length, const char *host, size_t host_length, strview *path) {
 *path = (strview){};
 if(memchr(input, '\0', input_length)) return false;
 const size_t prefix_length = url_prefix((strview){input, input_length});
 if(!prefix_length) return false;
 size_t slash = prefix_length;
 while(slash < input_length && input[slash] != '/') ++slash;
 if(slash == input_length || slash == prefix_length) return false;
 const size_t auth_len = slash - prefix_length;
 if(auth_len != host_length || !srcurl_matches_domain(input + prefix_length, auth_len, host, host_length)) return false;
 *path = (strview){input + slash + 1, input_length - slash - 1};
 return true;
}
bool url_parts(const char *input, size_t input_length, char separator, strview *type, strview *id) {
 *type = *id = (strview){};
 if(memchr(input, '\0', input_length)) return false;
 const char *split = memchr(input, separator, input_length);
 if(!split) return false;
 const size_t type_len = (size_t)(split - input);
 const strview kind = {input, type_len};
 if(!text_is(kind, "track") && !text_is(kind, "album") && !text_is(kind, "playlist") && !text_is(kind, "artist")) return false;
 const char *id_data = split + 1;
 size_t id_length = input_length - type_len - 1;
 if(separator == '/') {
  size_t end = 0;
  while(end < id_length && id_data[end] != '?' && id_data[end] != '#') ++end;
  id_length = end;
  if(id_length && id_data[id_length - 1] == '/') --id_length;
 }
 if(!id_length) return false;
 *type = kind;
 *id = (strview){id_data, id_length};
 return true;
}
