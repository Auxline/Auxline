// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef struct StatsCollector StatsCollector;
typedef struct memstats {
 uint64_t free_bytes;
 uint64_t used_bytes;
 uint64_t allocated_bytes;
 uint64_t reservable_bytes;
} memstats;
typedef struct statssnap {
 int players;
 int playing_players;
 uint64_t uptime_ms;
 memstats memory;
 int cores;
 double system_load;
 double process_load;
 bool has_frame_stats;
 int64_t frames_sent;
 int64_t frames_nulled;
 int64_t frames_deficit;
} statssnap;
[[nodiscard]] StatsCollector *stats_create(void);
void stats_sample(StatsCollector *collector, size_t players, size_t playing_players, statssnap *out);
