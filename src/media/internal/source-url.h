// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
#include <stddef.h>
#include <stdint.h>
static constexpr size_t ref_max_bytes = 2048;
typedef enum source_url_status { source_url_ok = 0, url_bad_ref, url_bad_host } source_url_status;
static inline bool url_text_ok(strview url, bool fragment) {
 for(size_t i = 0; i < url.size; ++i) {
  const unsigned char c = (unsigned char)url.data[i];
  if(c <= 32 || c == 127 || c == '\\' || (!fragment && c == '#')) return false;
 }
 return true;
}
bool source_id_valid(const char *value, size_t length);
bool url_escapes_valid(const char *value, size_t length);
bool url_http_authority(const char *value, size_t length, bool *https, uint16_t *port);
bool url_has_authority(const char *value, size_t length);
bool srcurl_matches_domain(const char *host, size_t host_length, const char *domain, size_t domain_length);
bool url_catalog_path(const char *input, size_t input_length, const char *host, size_t host_length, strview *path);
bool url_parts(const char *input, size_t input_length, char separator, strview *type, strview *id);
source_url_status srcurl_check_ref(const char *value, size_t length);
source_url_status url_check_limit(const char *value, size_t length, size_t max_bytes);
