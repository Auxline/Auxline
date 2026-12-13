// SPDX-License-Identifier: Apache-2.0
#include "backoff.h"
void backoff_attempt(reconnect_wait *backoff) {
 if(backoff->attempts_in_row < 5) ++backoff->attempts_in_row;
}
uint32_t retry_delay_s(const reconnect_wait *backoff) {
 uint32_t attempts = backoff->attempts_in_row;
 if(!attempts) attempts = 1;
 if(attempts > 5) attempts = 5;
 uint32_t delay = 3U << (attempts - 1);
 if(delay > 30) delay = 30;
 return delay;
}
void backoff_reset(reconnect_wait *backoff) { *backoff = (reconnect_wait){}; }
