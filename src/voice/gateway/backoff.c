// SPDX-License-Identifier: Apache-2.0
#include "backoff.h"
void backoff_attempt(reconnect_wait *backoff) {
 if(backoff->attempts_in_row < 5) ++backoff->attempts_in_row;
}
uint32_t retry_delay_s(const reconnect_wait *backoff) {
 const uint32_t attempts = backoff->attempts_in_row;
 if(attempts >= 5) return 30;
 return 3U << (attempts ? attempts - 1U : 0U);
}
void backoff_reset(reconnect_wait *backoff) { *backoff = (reconnect_wait){}; }
