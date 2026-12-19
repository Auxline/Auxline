// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <yyjson.h>
[[nodiscard]] yyjson_doc *json_parse_gw(const uint8_t *bytes, size_t length);
bool gateway_read_key(const yyjson_val *data, uint8_t *key);
bool gateway_snowflake(const char *input, size_t length, uint64_t *output);
bool gateway_unsigned(const yyjson_val *value, uint64_t maximum, uint64_t *output);
bool uint_field(const yyjson_val *object, const char *name, uint64_t maximum, uint64_t *output);
bool heartbeat_interval(const yyjson_val *value, int *output);
