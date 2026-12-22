// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
#include <stddef.h>
#include <stdint.h>
static constexpr size_t ref_max_bytes = 2048;
typedef enum urlstatus { source_url_ok = 0, url_bad_ref, url_bad_host } urlstatus;
static inline bool url_text_ok(strview url, bool fragment) {
 for(size_t i = 0; i < url.size; ++i) {
  const unsigned char c = (unsigned char)url.data[i];
  if(c <= 32 || c == 127 || c == '\\' || (!fragment && c == '#')) return false;
 }
 return true;
}
bool source_id_valid(const char *value, size_t length);
bool escapesok(const char *value, size_t length);
bool ondomain(const char *host, size_t host_length, const char *domain, size_t domain_length);
bool url_catalog_path(const char *input, size_t input_length, const char *host, size_t host_length, strview *path);
bool url_parts(const char *input, size_t input_length, char separator, strview *type, strview *id);
urlstatus srcurl_check_ref(const char *value, size_t length);
