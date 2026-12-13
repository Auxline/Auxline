// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
static constexpr size_t keepalive_size = 8;
typedef struct {
 int64_t next_due_ns;
 uint32_t counter;
 bool active;
} keepalive_schedule;
void keepalive_start(keepalive_schedule *schedule, int64_t now_ns);
void keepalive_reset(keepalive_schedule *schedule);
bool keepalive_left(const keepalive_schedule *schedule, int64_t now_ns, int64_t *remaining_ns);
bool next_keepalive(keepalive_schedule *schedule, int64_t now_ns, uint8_t packet[keepalive_size]);
int64_t voice_idle_ns(int64_t now_ns, int64_t normal_by_ns, bool has_keepalive_left, int64_t keepalive_left_ns);
