// SPDX-License-Identifier: Apache-2.0
#include "stats.h"
#include "clock.h"
#include <inttypes.h>
#include <sched.h>
#include <stdio.h>
#include <sys/sysinfo.h>
#include <unistd.h>
static void ticks(uint64_t *total, uint64_t *idle) {
 uint64_t t[8] = {};
 FILE *file = fopen("/proc/stat", "r");
 if(file) {
  fscanf(file, "cpu %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64, &t[0], &t[1], &t[2], &t[3], &t[4], &t[5], &t[6], &t[7]);
  fclose(file);
 }
 *total = 0;
 for(size_t i = 0; i < _Countof(t); ++i) *total += t[i];
 *idle = t[3] + t[4];
}
statssnap statssample(void) {
 static statssnap s;
 static int64_t started, last;
 static uint64_t total, idle;
 static double used;
 const int64_t now = mono_ms();
 if(!started) started = now;
 if(now - last >= 1000) {
  uint64_t t, i;
  struct timespec cpu;
  cpu_set_t allowed;
  ticks(&t, &i);
  clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu);
  sched_getaffinity(0, sizeof(allowed), &allowed);
  const double spent = (double)cpu.tv_sec + (double)cpu.tv_nsec / 1e9;
  s.cores = CPU_COUNT(&allowed);
  if(last) s.cpuload = (spent - used) / ((double)(now - last) / 1000 * s.cores);
  if(last && t > total) s.sysload = 1 - (double)(i - idle) / (double)(t - total);
  last = now;
  total = t;
  idle = i;
  used = spent;
 }
 uint64_t all = 0, rss = 0;
 const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE);
 struct sysinfo info;
 FILE *file = fopen("/proc/self/statm", "r");
 if(file) {
  fscanf(file, "%" SCNu64 " %" SCNu64, &all, &rss);
  fclose(file);
 }
 sysinfo(&info);
 s.uptime_ms = now - started;
 s.used = rss * page;
 s.allocated = all * page;
 s.free = s.allocated - s.used;
 s.reservable = (uint64_t)info.totalram * info.mem_unit;
 return s;
}
