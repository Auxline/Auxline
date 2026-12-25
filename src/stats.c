// SPDX-License-Identifier: Apache-2.0
#include "stats.h"
#include "clock.h"
#include <sched.h>
#include <fcntl.h>
#include <sys/auxv.h>
#include <sys/sysinfo.h>
#include <unistd.h>
static void numbers(const char *path, uint64_t *out, size_t count) {
 char buf[512];
 const int file = open(path, O_RDONLY);
 read(file, buf, sizeof(buf));
 close(file);
 const char *p = buf;
 for(size_t i = 0; i < count; ++i) {
  while(*p < '0' || *p > '9') ++p;
  out[i] = 0;
  while(*p >= '0' && *p <= '9') out[i] = out[i] * 10 + (uint64_t)(*p++ - '0');
 }
}
static void ticks(uint64_t *total, uint64_t *idle) {
 uint64_t t[8] = {};
 numbers("/proc/stat", t, 8);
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
 uint64_t mem[2] = {};
 const uint64_t page = getauxval(AT_PAGESZ);
 struct sysinfo info;
 numbers("/proc/self/statm", mem, 2);
 const uint64_t all = mem[0], rss = mem[1];
 sysinfo(&info);
 s.uptime_ms = now - started;
 s.used = rss * page;
 s.allocated = all * page;
 s.free = s.allocated - s.used;
 s.reservable = (uint64_t)info.totalram * info.mem_unit;
 return s;
}
