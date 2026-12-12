// SPDX-License-Identifier: Apache-2.0
#include "ascii.h"
#include "links.h"
#include "internal/source-url.h"
#include <string.h>
bool sc_urn_valid(strview value) {
 static const char prefix[] = "soundcloud:tracks:";
 const size_t prefix_length = sizeof(prefix) - 1;
 if(value.size <= prefix_length || value.size > prefix_length + 20 || memcmp(value.data, prefix, prefix_length) || value.data[prefix_length] == '0') return false;
 for(size_t index = prefix_length; index < value.size; ++index) {
  const unsigned char character = (unsigned char)value.data[index];
  if(character < '0' || character > '9') return false;
 }
 return true;
}
static bool public_url_chars_ok(strview value) {
 if(!value.size || memchr(value.data, '\0', value.size) || memchr(value.data, '\\', value.size) || !url_escapes_valid(value.data, value.size)) return false;
 for(size_t index = 0; index < value.size; ++index) {
  const unsigned char character = (unsigned char)value.data[index];
  if(character <= 32 || character == 127) return false;
 }
 return true;
}
static bool public_path(strview value, const char *const *hosts, size_t host_count, strview *path) {
 static const char prefix[] = "https://";
 const size_t prefix_length = sizeof(prefix) - 1;
 if(value.size <= prefix_length || value.size > permalink_max || !ascii_eq(value.data, prefix, prefix_length) || !public_url_chars_ok(value)) return false;
 size_t slash = prefix_length;
 while(slash < value.size && value.data[slash] != '/' && value.data[slash] != '?' && value.data[slash] != '#') ++slash;
 if(slash == value.size || value.data[slash] != '/' || slash == prefix_length) return false;
 const size_t auth_len = slash - prefix_length;
 size_t index = 0;
 while(index < host_count && !(auth_len == strlen(hosts[index]) && ascii_eq(value.data + prefix_length, hosts[index], auth_len))) ++index;
 if(index == host_count) return false;
 size_t path_end = slash + 1;
 while(path_end < value.size && value.data[path_end] != '?' && value.data[path_end] != '#') ++path_end;
 *path = (strview){.data = value.data + slash + 1, .size = path_end - slash - 1};
 if(path->size && path->data[path->size - 1U] == '/') --path->size;
 return true;
}
static bool sc_path_valid(strview path) {
 size_t slash = 0;
 while(slash < path.size && path.data[slash] != '/') ++slash;
 if(!slash || slash == path.size || slash + 1 == path.size) return false;
 size_t start = slash + 1;
 if(path.size - start > 5 && !memcmp(path.data + start, "sets/", 5)) start += 5;
 for(size_t index = start; index < path.size; ++index)
  if(path.data[index] == '/') return false;
 for(size_t index = 0; index < path.size; ++index) {
  const unsigned char character = (unsigned char)path.data[index];
  if(!(ascii_alnum(character) || character == '-' || character == '_' || character == '/')) return false;
 }
 return true;
}
static bool output_url(const char *prefix, strview path, char *out, size_t capacity, size_t *length) {
 const size_t start = strlen(prefix);
 if(capacity <= start || path.size >= capacity - start) return false;
 memcpy(out, prefix, start);
 memcpy(out + start, path.data, path.size);
 *length = start + path.size;
 out[*length] = 0;
 return true;
}
bool norm_permalink(strview value, char *output, size_t capacity, size_t *length) {
 static const char *const hosts[] = {"soundcloud.com", "www.soundcloud.com", "m.soundcloud.com"};
 *length = 0;
 strview path;
 return public_path(value, hosts, _Countof(hosts), &path) && sc_path_valid(path) && output_url("https://soundcloud.com/", path, output, capacity, length);
}
bool clean_sc_link(strview value, char *output, size_t capacity, size_t *length) {
 static const char *const hosts[] = {"on.soundcloud.com"};
 *length = 0;
 strview path;
 if(!public_path(value, hosts, _Countof(hosts), &path) || !path.size || path.size > 128) return false;
 for(size_t i = 0; i < path.size; ++i) {
  const unsigned char c = (unsigned char)path.data[i];
  if(!ascii_alnum(c) && c != '-' && c != '_') return false;
 }
 return output_url("https://on.soundcloud.com/", path, output, capacity, length);
}
