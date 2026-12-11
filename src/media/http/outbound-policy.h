// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "webcurl.h"
#include <stddef.h>
#include <stdint.h>
static constexpr size_t url_max_bytes = 8192;
typedef struct outbound_url {
 char value[url_max_bytes + 1U];
 size_t value_length;
 char host[255UL + 1U];
 size_t host_length;
 uint16_t port;
 bool https;
} outbound_url;
bool out_numeric_addr(const webcurl_url *url, webcurl_address *address);
bool out_addr_allowed(const struct sockaddr *address, size_t length, uint16_t port);
bool out_parse_url(const char *value, size_t length, outbound_url *output);
bool resolve_redirect(const char *base, size_t base_length, const char *location, size_t location_len, outbound_url *output);
