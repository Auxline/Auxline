// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <yyjson.h>
#include <stddef.h>
#include <stdint.h>
#include "../session/registry.h"
typedef enum filters_status : uint8_t { filters_ok = 0, filters_invalid, filters_unsupported } filters_status;
typedef struct filter_patch {
 bool present;
 uint16_t requested;
 filter_values values;
} filter_patch;
filters_status filters_parse(const yyjson_val *root, filter_patch *patch, bool compat);
bool filters_equal(const filter_values *a, const filter_values *b);
