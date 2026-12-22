// SPDX-License-Identifier: Apache-2.0
#include "metrics.h"
#include "sources.h"
#include "playback/deck.h"
#include <inttypes.h>
#include <stdatomic.h>
static const char *const outcomes[] = {"empty", "track", "search", "playlist", "error", "cancelled"};
static const char *const reasons[] = {[endfinished] = "finished", [endreplaced] = "replaced", [endstopped] = "stopped", [endfailed] = "failed"};
static const char *const phases[] = {"load", "first_audio", "seek"};
static constexpr int64_t edges[] = {5, 20, 50, 100, 250, 500, 1000, 2500, 5000};
static struct { atomic_uint_fast64_t ok, failed; } resolves[sourceslen + 1];
static atomic_uint_fast64_t loads[sourceslen + 1][_Countof(outcomes)];
static atomic_uint_fast64_t plays[sourceslen + 2], ends[_Countof(reasons)], faults[4], drops;
static struct { atomic_uint_fast64_t bins[_Countof(edges) + 1], sum; } spans[_Countof(phases)];
static void tick(atomic_uint_fast64_t *count) { atomic_fetch_add_explicit(count, 1, memory_order_relaxed); }
static uint64_t readcount(const atomic_uint_fast64_t *count) { return atomic_load_explicit(count, memory_order_relaxed); }
size_t metricsrc(strview name) {
 const size_t index = sourceindex(name);
 return index + (index == sourceslen && !textis(name, "http"));
}
static const char *sourcename(size_t source) {
 if(source < sourceslen) return allsources[source].name.data;
 return source == sourceslen ? "http" : "other";
}
void metricload(size_t source, mediastatus status, loadkind kind) {
 tick(status == mediaok ? &resolves[source].ok : &resolves[source].failed);
 tick(&loads[source][status == mediaok ? (int)kind : status == cancelled ? 5 : status == nomatch || status == nosource ? loadempty : 4]);
}
void metricplay(size_t source) { tick(&plays[source]); }
void metricend(unsigned reason) { tick(&ends[reason]); }
void metricdrop(void) { tick(&drops); }
void metricfault(bool voice, mediastatus why) {
 const bool media = why == badmedia || why == baddecode, source = why == nonetwork || why == noaccess || why == timedout || why == nosource || why == nomatch;
 tick(&faults[voice ? 2 : media ? 1 : source ? 0 : 3]);
}
void metrictime(enum metricphase phase, int64_t ms) {
 size_t bin = 0;
 while(bin < _Countof(edges) && ms > edges[bin]) ++bin;
 tick(&spans[phase].bins[bin]);
 atomic_fetch_add_explicit(&spans[phase].sum, (uint64_t)ms, memory_order_relaxed);
}
static void head(json *b, const char *name, const char *type) { add(b, "# TYPE auxline_%s %s\n", name, type); }
void putmetrics(json *b) {
 head(b, "source_resolves_total", "counter");
 for(size_t s = 0; s < _Countof(resolves); ++s)
  add(b, "auxline_source_resolves_total{source=\"%s\",result=\"ok\"} %" PRIu64 "\nauxline_source_resolves_total{source=\"%s\",result=\"failed\"} %" PRIu64 "\n", sourcename(s),
      readcount(&resolves[s].ok), sourcename(s), readcount(&resolves[s].failed));
 head(b, "loads_total", "counter");
 for(size_t s = 0; s < _Countof(loads); ++s)
  for(size_t k = 0; k < _Countof(outcomes); ++k) add(b, "auxline_loads_total{source=\"%s\",result=\"%s\"} %" PRIu64 "\n", sourcename(s), outcomes[k], readcount(&loads[s][k]));
 head(b, "plays_total", "counter");
 for(size_t s = 0; s < _Countof(plays); ++s) add(b, "auxline_plays_total{source=\"%s\"} %" PRIu64 "\n", sourcename(s), readcount(&plays[s]));
 head(b, "track_ends_total", "counter");
 for(size_t i = 0; i < _Countof(ends); ++i) add(b, "auxline_track_ends_total{reason=\"%s\"} %" PRIu64 "\n", reasons[i], readcount(&ends[i]));
 head(b, "playback_faults_total", "counter");
 for(size_t i = 0; i < _Countof(faults); ++i)
  add(b, "auxline_playback_faults_total{stage=\"%s\"} %" PRIu64 "\n", ((const char *const[]){"source", "decode", "voice", "other"})[i], readcount(&faults[i]));
 head(b, "voice_drops_total", "counter");
 add(b, "auxline_voice_drops_total %" PRIu64 "\n", readcount(&drops));
 head(b, "duration_seconds", "histogram");
 for(size_t p = 0; p < _Countof(spans); ++p) {
  uint64_t count = 0;
  for(size_t i = 0; i < _Countof(edges); ++i) {
   count += readcount(&spans[p].bins[i]);
   add(b, "auxline_duration_seconds_bucket{phase=\"%s\",le=\"%.3f\"} %" PRIu64 "\n", phases[p], (double)edges[i] / 1000, count);
  }
  count += readcount(&spans[p].bins[_Countof(edges)]);
  const uint64_t ms = readcount(&spans[p].sum);
  add(b,
      "auxline_duration_seconds_bucket{phase=\"%s\",le=\"+Inf\"} %" PRIu64 "\nauxline_duration_seconds_count{phase=\"%s\"} %" PRIu64
      "\nauxline_duration_seconds_sum{phase=\"%s\"} %" PRIu64 ".%03" PRIu64 "\n",
      phases[p], count, phases[p], count, phases[p], ms / 1000, ms % 1000);
 }
}
