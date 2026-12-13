// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
bool close_stops_retry(uint16_t code);
[[nodiscard]] const char *voice_close_reason(uint16_t code);
