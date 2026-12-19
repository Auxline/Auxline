// SPDX-License-Identifier: Apache-2.0
#include "clock.h"
#include "process.h"
#include <inttypes.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysinfo.h>
#include <time.h>
#include <unistd.h>
typedef struct cputicks {
 uint64_t total;
 uint64_t idle;
} cputicks;
struct StatsCollector {
 uint64_t started_ms;
 uint64_t prev_wall_ms;
 cputicks prev_system;
 double prev_process_s;
 int cores;
 uint64_t page_size;
 double system_load;
 double process_load;
 bool has_system;
};
static memstats platform_memory(uint64_t page_size) {
 uint64_t virtual_pages = 0, resident_pages = 0;
 FILE *file = fopen("/proc/self/statm", "r");
 if(file) {
  (void)fscanf(file, "%" SCNu64 " %" SCNu64, &virtual_pages, &resident_pages);
  fclose(file);
 }
 struct sysinfo info;
 sysinfo(&info);
 const uint64_t used = resident_pages * page_size, allocated = virtual_pages * page_size;
 return (memstats){allocated - used, used, allocated, (uint64_t)info.totalram * info.mem_unit};
}
static int platform_cores(void) {
 cpu_set_t allowed;
 sched_getaffinity(0, sizeof(allowed), &allowed);
 return CPU_COUNT(&allowed);
}
static bool system_cpu_ticks(cputicks *out) {
 FILE *file = fopen("/proc/stat", "r");
 if(!file) return false;
 char label[4] = {};
 uint64_t ticks[8];
 int read = fscanf(file, "%3s %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64, label, &ticks[0], &ticks[1], &ticks[2], &ticks[3],
                   &ticks[4], &ticks[5], &ticks[6], &ticks[7]);
 fclose(file);
 if(read != 9 || strcmp(label, "cpu")) return false;
 uint64_t total = 0;
 for(size_t i = 0; i < 8; ++i) total += ticks[i];
 *out = (cputicks){.total = total, .idle = ticks[3] + ticks[4]};
 return true;
}
static double process_cpu_s(void) {
 struct timespec elapsed;
 clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &elapsed);
 return (double)elapsed.tv_sec + (double)elapsed.tv_nsec / 1000000000.0;
}
static void refresh_cpu(StatsCollector *collector, uint64_t now) {
 if(now - collector->prev_wall_ms < 1000) return;
 double wall = (double)(now - collector->prev_wall_ms) / 1000.0;
 cputicks current = {};
 bool has_system = system_cpu_ticks(&current);
 collector->system_load = 0.0;
 const cputicks *previous = &collector->prev_system;
 if(has_system && collector->has_system && current.total > previous->total)
  collector->system_load = 1.0 - (double)(current.idle - previous->idle) / (double)(current.total - previous->total);
 const double process = process_cpu_s();
 collector->process_load = (process - collector->prev_process_s) / (wall * collector->cores);
 collector->prev_wall_ms = now;
 collector->prev_system = current;
 collector->prev_process_s = process;
 collector->has_system = has_system;
}
StatsCollector *stats_create(void) {
 StatsCollector *collector = calloc(1, sizeof(*collector));
 if(!collector) return nullptr;
 collector->started_ms = mono_ms();
 collector->prev_wall_ms = collector->started_ms;
 collector->cores = platform_cores();
 collector->page_size = (uint64_t)sysconf(_SC_PAGESIZE);
 collector->has_system = system_cpu_ticks(&collector->prev_system);
 collector->prev_process_s = process_cpu_s();
 return collector;
}
void stats_sample(StatsCollector *collector, size_t players, size_t playing_players, statssnap *out) {
 const uint64_t now = mono_ms();
 refresh_cpu(collector, now);
 *out = (statssnap){.players = (int)players,
                    .playing_players = (int)playing_players,
                    .uptime_ms = now - collector->started_ms,
                    .memory = platform_memory(collector->page_size),
                    .cores = collector->cores,
                    .system_load = collector->system_load,
                    .process_load = collector->process_load};
}
