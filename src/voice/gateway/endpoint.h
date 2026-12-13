// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
typedef struct {
 char host[251];
 size_t host_length;
 char target[sizeof("/18446744073709551615?v=8")];
 size_t target_length;
 int port;
} gateway_endpoint;
bool endpoint_parse(const char *text, size_t text_length, gateway_endpoint *endpoint);
