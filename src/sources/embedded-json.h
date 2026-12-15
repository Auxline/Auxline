// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
#include <yyjson.h>
static inline bool script_space(unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }
[[nodiscard]] yyjson_doc *read_object(strview input);
[[nodiscard]] yyjson_doc *embedded(strview script, const char *marker);
