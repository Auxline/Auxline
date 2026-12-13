// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static constexpr size_t discovery_size = 74;
typedef struct {
 int64_t started_at_ns;
 int64_t next_probe_atns;
 bool active;
} discovery_schedule_at;
typedef struct {
 char ip[16];
 uint16_t port;
} discovered_addr;
void discovery_begin(discovery_schedule_at *schedule, int64_t now_ns);
bool discovery_late(const discovery_schedule_at *schedule, int64_t now_ns);
bool udp_probe_due(discovery_schedule_at *schedule, int64_t now_ns);
void discovery_reset(discovery_schedule_at *schedule);
void make_discovery(uint32_t ssrc, uint8_t packet[discovery_size]);
bool parse_discovery(const uint8_t *response, size_t length, uint32_t expected_ssrc, discovered_addr *output);
