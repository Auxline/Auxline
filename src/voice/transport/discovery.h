// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static constexpr size_t discovery_size = 74;
typedef struct {
 int64_t started_at_ns;
 int64_t next_probe_atns;
} probetimer;
typedef struct {
 char ip[16];
 uint16_t port;
} discovered_addr;
void discovery_begin(probetimer *schedule, int64_t now_ns);
bool discovery_late(const probetimer *schedule, int64_t now_ns);
bool udp_probe_due(probetimer *schedule, int64_t now_ns);
void discovery_reset(probetimer *schedule);
void make_discovery(uint32_t ssrc, uint8_t packet[discovery_size]);
bool parse_discovery(const uint8_t *response, size_t length, uint32_t expected_ssrc, discovered_addr *output);
