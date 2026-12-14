// SPDX-License-Identifier: Apache-2.0
#include "clock.h"
#include "process.h"
#include <inttypes.h>
#include <limits.h>
#include <sched.h>
#include <stdckdint.h>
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
 bool has_process;
};
static uint64_t saturated_add(uint64_t a, uint64_t b) {
 uint64_t result;
 return ckd_add(&result, a, b) ? UINT64_MAX : result;
}
static int bounded_count(uint64_t count) { return count > INT_MAX ? INT_MAX : (int)count; }
static double bounded_load(double load) { return load < 0.0 ? 0.0 : load > 1.0 ? 1.0 : load; }
static uint64_t scaled(uint64_t pages, uint64_t unit) {
 uint64_t result;
 return ckd_mul(&result, pages, unit) ? UINT64_MAX : result;
}
static memstats platform_memory(uint64_t page_size) {
 uint64_t virtual_pages = 0, resident_pages = 0;
 FILE *file = fopen("/proc/self/statm", "r");
 if(file) {
  const int read = fscanf(file, "%" SCNu64 " %" SCNu64, &virtual_pages, &resident_pages);
  const int close_status = fclose(file);
  if(read != 2 || close_status) virtual_pages = resident_pages = 0;
 }
 const uint64_t used = scaled(resident_pages, page_size);
 uint64_t allocated = scaled(virtual_pages, page_size);
 if(allocated < used) allocated = used;
 struct sysinfo info;
 const uint64_t physical = sysinfo(&info) == 0 ? scaled(info.totalram, info.mem_unit) : allocated;
 return (memstats){allocated - used, used, allocated, physical < allocated ? allocated : physical};
}
static int platform_cores(void) {
 cpu_set_t allowed;
 CPU_ZERO(&allowed);
 if(!sched_getaffinity(0, sizeof(allowed), &allowed)) {
  int count = CPU_COUNT(&allowed);
  if(count > 0) return count;
 }
 long available = sysconf(_SC_NPROCESSORS_ONLN);
 return available > 0 ? bounded_count((uint64_t)available) : 1;
}
static bool system_cpu_ticks(cputicks *out) {
 FILE *file = fopen("/proc/stat", "r");
 if(!file) return false;
 char label[4] = {};
 uint64_t ticks[8];
 int read = fscanf(file, "%3s %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64, label, &ticks[0], &ticks[1], &ticks[2], &ticks[3],
                   &ticks[4], &ticks[5], &ticks[6], &ticks[7]);
 const int close_status = fclose(file);
 if(read != 9 || close_status || strcmp(label, "cpu")) return false;
 uint64_t total = 0;
 for(size_t i = 0; i < 8; ++i) total = saturated_add(total, ticks[i]);
 *out = (cputicks){.total = total, .idle = saturated_add(ticks[3], ticks[4])};
 return true;
}
static bool process_cpu_s(double *out) {
 struct timespec elapsed;
 if(clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &elapsed)) return false;
 *out = (double)elapsed.tv_sec + (double)elapsed.tv_nsec / 1000000000.0;
 return true;
}
static void refresh_cpu(StatsCollector *collector, uint64_t now) {
 if(now < collector->prev_wall_ms || now - collector->prev_wall_ms < 1000) return;
 double wall = (double)(now - collector->prev_wall_ms) / 1000.0;
 cputicks current = {};
 bool has_system = system_cpu_ticks(&current);
 collector->system_load = 0.0;
 const cputicks *previous = &collector->prev_system;
 if(has_system && collector->has_system && current.total > previous->total && current.idle >= previous->idle)
  collector->system_load = bounded_load(1.0 - (double)(current.idle - previous->idle) / (double)(current.total - previous->total));
 double process = 0.0;
 bool has_process = process_cpu_s(&process);
 collector->process_load =
 has_process && collector->has_process && process >= collector->prev_process_s ? bounded_load((process - collector->prev_process_s) / (wall * collector->cores)) : 0.0;
 collector->prev_wall_ms = now;
 collector->prev_system = current;
 collector->prev_process_s = process;
 collector->has_system = has_system;
 collector->has_process = has_process;
}
StatsCollector *stats_create(void) {
 StatsCollector *collector = calloc(1, sizeof(*collector));
 if(!collector) return nullptr;
 if(!mono_ms(&collector->started_ms)) {
  free(collector);
  return nullptr;
 }
 collector->prev_wall_ms = collector->started_ms;
 collector->cores = platform_cores();
 const long page_size = sysconf(_SC_PAGESIZE);
 collector->page_size = page_size > 0 ? (uint64_t)page_size : 4096;
 collector->has_system = system_cpu_ticks(&collector->prev_system);
 collector->has_process = process_cpu_s(&collector->prev_process_s);
 return collector;
}
bool stats_sample(StatsCollector *collector, size_t players, size_t playing_players, statssnap *out) {
 uint64_t now;
 if(!mono_ms(&now) || now < collector->started_ms) return false;
 refresh_cpu(collector, now);
 *out = (statssnap){.players = bounded_count(players),
                    .playing_players = bounded_count(playing_players > players ? players : playing_players),
                    .uptime_ms = now - collector->started_ms,
                    .memory = platform_memory(collector->page_size),
                    .cores = collector->cores,
                    .system_load = collector->system_load,
                    .process_load = collector->process_load};
 return true;
}
