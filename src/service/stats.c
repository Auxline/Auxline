// SPDX-License-Identifier: Apache-2.0
#include "service/service.h"
static const char *const outcomes[]= {"empty", "track", "search", "playlist", "error", "cancelled"};
static const char *const reasons[]= {[enddone]= "finished", [endswap]= "replaced", [endstop]= "stopped", [endfailed]= "failed"};
static const char *const phases[]= {"load", "first_audio", "seek"};
static constexpr i64 edges[]= {5, 20, 50, 100, 250, 500, 1000, 2500, 5000};
static struct { au64 ok, failed; } resolves[srcslen];
static au64 loads[srcslen][countof(outcomes)];
static au64 plays[srcslen + 1], ends[countof(reasons)], faults[3], drops;
static struct { au64 bins[countof(edges) + 1], sum; } spans[countof(phases)];
static void tick(au64 *count) { aadd(count, 1, relaxed); }
static u64 readcount(const au64 *count) { return aload(count, relaxed); }
static const char *srcname(uz source) { return source < srcslen ? allsrc[source].name.data : "other"; }
void metload(uz source, mstatus status, loadkind kind) {
 tick(status == mediaok ? &resolves[source].ok : &resolves[source].failed);
 tick(&loads[source][status == mediaok ? (int)kind : status == cancelled ? 5 : status == nomatch || status == nosource ? loadempty : 4]);
}
void metplay(strview source) { tick(&plays[srcindex(source)]); }
void metend(unsigned reason) { tick(&ends[reason]); }
void metdrop(void) { tick(&drops); }
void metfault(mstatus why) {
 const bool media= why == badmedia, source= why == nonetwork || why == noaccess || why == timedout || why == nosource || why == nomatch;
 tick(&faults[media ? 1 : source ? 0 : 2]);
}
void mettime(enum metphase phase, i64 ms) {
 uz bin= 0;
 while(bin < countof(edges) && ms > edges[bin]) ++bin;
 tick(&spans[phase].bins[bin]);
 aadd(&spans[phase].sum, (u64)ms, relaxed);
}
static void head(json *b, const char *name, const char *type) { add(b, "# TYPE auxline_%s %s\n", name, type); }
void putmet(json *b) {
 head(b, "source_resolves_total", "counter");
 for(uz s= 0; s < countof(resolves); ++s)
  add(b, "auxline_source_resolves_total{source=\"%s\",result=\"ok\"} %lu\nauxline_source_resolves_total{source=\"%s\",result=\"failed\"} %lu\n", srcname(s),
      readcount(&resolves[s].ok), srcname(s), readcount(&resolves[s].failed));
 head(b, "loads_total", "counter");
 for(uz s= 0; s < countof(loads); ++s)
  for(uz k= 0; k < countof(outcomes); ++k) add(b, "auxline_loads_total{source=\"%s\",result=\"%s\"} %lu\n", srcname(s), outcomes[k], readcount(&loads[s][k]));
 head(b, "plays_total", "counter");
 for(uz s= 0; s < countof(plays); ++s) add(b, "auxline_plays_total{source=\"%s\"} %lu\n", srcname(s), readcount(&plays[s]));
 head(b, "track_ends_total", "counter");
 for(uz i= 0; i < countof(ends); ++i) add(b, "auxline_track_ends_total{reason=\"%s\"} %lu\n", reasons[i], readcount(&ends[i]));
 head(b, "playback_faults_total", "counter");
 for(uz i= 0; i < countof(faults); ++i) add(b, "auxline_playback_faults_total{stage=\"%s\"} %lu\n", ((const char *const[]){"source", "decode", "other"})[i], readcount(&faults[i]));
 head(b, "voice_drops_total", "counter");
 add(b, "auxline_voice_drops_total %lu\n", readcount(&drops));
 head(b, "duration_seconds", "histogram");
 for(uz p= 0; p < countof(spans); ++p) {
  u64 count= 0;
  for(uz i= 0; i < countof(edges); ++i) {
   count+= readcount(&spans[p].bins[i]);
   add(b, "auxline_duration_seconds_bucket{phase=\"%s\",le=\"%.3f\"} %lu\n", phases[p], (double)edges[i] / 1000, count);
  }
  count+= readcount(&spans[p].bins[countof(edges)]);
  const u64 ms= readcount(&spans[p].sum);
  add(b, "auxline_duration_seconds_bucket{phase=\"%s\",le=\"+Inf\"} %lu\nauxline_duration_seconds_count{phase=\"%s\"} %lu\nauxline_duration_seconds_sum{phase=\"%s\"} %lu.%03lu\n",
      phases[p], count, phases[p], count, phases[p], ms / 1000, ms % 1000);
 }
}
static void numbers(const char *path, u64 *out, uz count) {
 u8 buf[512];
 const int file= open(path, ordonly);
 read(file, buf, sizeof(buf));
 close(file);
 const u8 *p= buf;
 for(uz i= 0; i < count; ++i) {
  while(!asciinum(*p)) ++p;
  out[i]= 0;
  while(asciinum(*p)) out[i]= out[i] * 10 + *p++ - '0';
 }
}
static void ticks(u64 *total, u64 *idle) {
 u64 t[8];
 numbers("/proc/stat", t, 8);
 *total= 0;
 for(uz i= 0; i < countof(t); ++i) *total+= t[i];
 *idle= t[3] + t[4];
}
statssnap statstick(void) {
 static statssnap s;
 static i64 started, last;
 static u64 total, idle;
 static double used;
 const i64 now= monoms();
 if(!started) started= now;
 if(now - last >= 1000) {
  u64 t, i;
  struct timespec cpu;
  cpuset allowed;
  ticks(&t, &i);
  clockget(cputime, &cpu);
  cpusof(0, sizeof(allowed), &allowed);
  const double spent= (double)cpu.sec + (double)cpu.ns / 1e9;
  s.cores= cpucount(&allowed);
  if(last) s.cpuload= (spent - used) / ((double)(now - last) / 1000 * s.cores);
  if(last && t > total) s.sysload= 1 - (double)(i - idle) / (double)(t - total);
  last= now;
  total= t;
  idle= i;
  used= spent;
 }
 u64 mem[2];
 const u64 page= getauxval(atpage);
 struct sysinfo info;
 numbers("/proc/self/statm", mem, 2);
 sysinfo(&info);
 s.upms= now - started;
 s.used= mem[1] * page;
 s.allocated= mem[0] * page;
 s.free= s.allocated - s.used;
 s.resv= (u64)info.totalram * info.unit;
 return s;
}
