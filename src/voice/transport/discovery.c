// SPDX-License-Identifier: Apache-2.0
#include "discovery.h"
#include "udp.h"
#include "byte-order.h"
#include "../timing.h"
#include <string.h>
void discovery_begin(discovery_schedule_at *schedule, int64_t now_ns) {
 schedule->started_at_ns = now_ns;
 schedule->next_probe_atns = now_ns;
 schedule->active = true;
}
bool discovery_late(const discovery_schedule_at *schedule, int64_t now_ns) {
 if(!schedule->active || now_ns < schedule->started_at_ns) return false;
 return time_diff_sat(now_ns, schedule->started_at_ns) >= INT64_C(15'000'000'000);
}
bool udp_probe_due(discovery_schedule_at *schedule, int64_t now_ns) {
 if(!schedule->active || discovery_late(schedule, now_ns) || now_ns < schedule->next_probe_atns) return false;
 schedule->next_probe_atns = time_add_sat(now_ns, INT64_C(500'000'000));
 return true;
}
void discovery_reset(discovery_schedule_at *schedule) { *schedule = (discovery_schedule_at){}; }
void make_discovery(uint32_t ssrc, uint8_t packet[discovery_size]) {
 memset(packet, 0, discovery_size);
 write_be16(packet, 1);
 write_be16(packet + 2, 70);
 write_be32(packet + 4, ssrc);
}
bool parse_discovery(const uint8_t *response, size_t length, uint32_t expected_ssrc, discovered_addr *output) {
 if(length != discovery_size || response[0] || response[1] != 2 || response[2] || response[3] != 70 || read_be32(response + 4) != expected_ssrc) return false;
 const uint8_t *ip_bytes = response + 8;
 const uint8_t *terminator = memchr(ip_bytes, 0, 16);
 if(!terminator || terminator == ip_bytes) return false;
 const size_t ip_length = (size_t)(terminator - ip_bytes);
 char ip[16] = {};
 memcpy(ip, ip_bytes, ip_length);
 if(!ipv4_is_global(ip, ip_length)) return false;
 const uint16_t port = read_be16(response + 72);
 if(!port) return false;
 *output = (typeof(*output)){.port = port};
 memcpy(output->ip, ip, ip_length + 1);
 return true;
}
