// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
typedef struct { uint32_t attempts_in_row; } reconnect_wait;
void backoff_attempt(reconnect_wait *backoff);
uint32_t retry_delay_s(const reconnect_wait *backoff);
void backoff_reset(reconnect_wait *backoff);
