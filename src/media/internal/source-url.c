// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "form.h"
#include "source-url.h"
#include "utf8.h"
#include "webcurl.h"
#include <string.h>
bool source_id_valid(const char *value, size_t length) {
 if(!utf8_text(value, length, 0)) return false;
 for(size_t index = 0; index < length; ++index)
  if(value[index] != ' ') return true;
 return false;
}
bool url_escapes_valid(const char *value, size_t length) {
 unsigned char byte;
 for(size_t index = 0; index < length; ++index)
  if(!url_byte((strview){value, length}, &index, &byte, false)) return false;
 return true;
}
static bool url_syntax_valid(const char *value, size_t length) {
 if(!length || length > ref_max_bytes || !url_text_ok((strview){value, length}, false) || !url_escapes_valid(value, length) || !utf8_text(value, length, 2 | 1)) return false;
 static const char allowed[] = "-._~:/?@!$&'()*+,;=%[]";
 for(size_t index = 0; index < length; ++index) {
  const unsigned char character = (unsigned char)value[index];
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
source_url_status srcurl_check_ref(const char *value, size_t length) {
 if(!url_syntax_valid(value, length)) return url_bad_ref;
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
  char absolute[ref_max_bytes + 6];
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
static size_t url_prefix(strview url) {
 if(text_starts_ci(url, "https://")) return 8;
 return text_starts_ci(url, "http://") ? 7 : 0;
}
bool url_has_authority(const char *value, size_t length) {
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
 const size_t prefix_length = url_prefix((strview){input, input_length});
 if(!prefix_length) return false;
 strview tail = {input + prefix_length, input_length - prefix_length};
 const strview authority = text_split(&tail, '/');
 if(!tail.data || !authority.size || !text_equal_ci(authority, (strview){host, host_length})) return false;
 *path = tail;
 return true;
}
bool url_parts(const char *input, size_t input_length, char separator, strview *type, strview *id) {
 *type = *id = (strview){};
 strview tail = {input, input_length};
 const strview kind = text_split(&tail, separator);
 if(!tail.data || (!text_is(kind, "track") && !text_is(kind, "album") && !text_is(kind, "playlist") && !text_is(kind, "artist"))) return false;
 if(separator == '/') {
  size_t end = 0;
  while(end < tail.size && tail.data[end] != '?' && tail.data[end] != '#') ++end;
  tail.size = end - (end && tail.data[end - 1] == '/');
 }
 if(!tail.size) return false;
 *type = kind;
 *id = tail;
 return true;
}
