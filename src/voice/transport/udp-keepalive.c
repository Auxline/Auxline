// SPDX-License-Identifier: Apache-2.0
#include "udp-keepalive.h"
#include "../timing.h"
#include <string.h>
void keepalive_start(keepalive_schedule *schedule, int64_t now_ns) {
 schedule->active = true;
 schedule->next_due_ns = time_add_sat(now_ns, INT64_C(5'000'000'000));
}
void keepalive_reset(keepalive_schedule *schedule) {
 schedule->active = false;
 schedule->next_due_ns = 0;
}
bool keepalive_left(const keepalive_schedule *schedule, int64_t now_ns, int64_t *remaining_ns) {
 if(!schedule->active) return false;
 *remaining_ns = time_diff_sat(schedule->next_due_ns, now_ns);
 return true;
}
bool next_keepalive(keepalive_schedule *schedule, int64_t now_ns, uint8_t packet[keepalive_size]) {
 if(!schedule->active || now_ns < schedule->next_due_ns) return false;
 memset(packet, 0, keepalive_size);
 const uint32_t counter = schedule->counter++;
 packet[0] = (uint8_t)counter;
 packet[1] = (uint8_t)(counter >> 8);
 packet[2] = (uint8_t)(counter >> 16);
 packet[3] = (uint8_t)(counter >> 24);
 schedule->next_due_ns = time_add_sat(now_ns, INT64_C(5'000'000'000));
 return true;
}
int64_t voice_idle_ns(int64_t now_ns, int64_t normal_by_ns, bool has_keepalive_left, int64_t keepalive_left_ns) {
 int64_t remaining_ns = time_diff_sat(normal_by_ns, now_ns);
 if(has_keepalive_left && keepalive_left_ns < remaining_ns) remaining_ns = keepalive_left_ns > 0 ? keepalive_left_ns : 0;
 return remaining_ns;
}
