// SPDX-License-Identifier: Apache-2.0
#include "metrics.h"
#include "sources.h"
#include "playback/deck.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
static const char *const outcomes[] = {"empty", "track", "search", "playlist", "error", "cancelled"};
static const char *const reasons[] = {
[end_finished] = "finished", [end_replaced] = "replaced", [end_stopped] = "stopped", [end_failed] = "failed", [end_cleanup] = "cleanup",
};
static const char *const stages[] = {"source", "decode", "voice", "other"};
static const char *const phases[] = {"load", "first_audio", "seek"};
static constexpr uint64_t edges[] = {5, 20, 50, 100, 250, 500, 1000, 2500, 5000};
static struct { atomic_uint_fast64_t ok, failed; } resolves[sources_len + 1];
static atomic_uint_fast64_t loads[sources_len + 1][_Countof(outcomes)];
static atomic_uint_fast64_t plays[sources_len + 2], ends[_Countof(reasons)], faults[_Countof(stages)], drops;
static struct { atomic_uint_fast64_t bins[_Countof(edges) + 1], sum; } spans[_Countof(phases)];
static void tick(atomic_uint_fast64_t *count) { atomic_fetch_add_explicit(count, 1, memory_order_relaxed); }
static uint64_t read_count(const atomic_uint_fast64_t *count) { return atomic_load_explicit(count, memory_order_relaxed); }
size_t metric_source(strview name) {
 const size_t index = source_index(name);
 return index + (index == sources_len && !text_is(name, "http"));
}
static const char *source_name(size_t source) {
 if(source < sources_len) return sources_entries[source].name.data;
 return source == sources_len ? "http" : "other";
}
void metric_resolved(size_t source, media_result status) { tick(status == result_ok ? &resolves[source].ok : &resolves[source].failed); }
void metric_load(size_t source, media_result status, load_kind kind, uint32_t error) {
 if(status == result_ok) tick(&loads[source][kind]);
 else if(status == result_cancelled) tick(&loads[source][5]);
 else if(error == error_no_matches || error == error_no_source) tick(&loads[source][load_empty]);
 else tick(&loads[source][4]);
}
void metric_play(size_t source) { tick(&plays[source]); }
void metric_end(unsigned reason) { tick(&ends[reason]); }
void metric_drop(void) { tick(&drops); }
void metric_fault(unsigned domain, uint32_t error) {
 unsigned stage = 3;
 if(domain == deck_error_voice) stage = 2;
 else if(domain == deck_error_pipe) {
  if(error == bad_media_err || error == error_decode) stage = 1;
  else if(error == error_network || error == access_err || error == error_timeout || error == error_no_source || error == error_no_matches) stage = 0;
 }
 tick(&faults[stage]);
}
void metric_time(enum metric_phase phase, uint64_t elapsed_ms) {
 size_t bin = 0;
 while(bin < _Countof(edges) && elapsed_ms > edges[bin]) ++bin;
 tick(&spans[phase].bins[bin]);
 atomic_fetch_add_explicit(&spans[phase].sum, elapsed_ms, memory_order_relaxed);
}
[[gnu::format(printf, 4, 5)]]
static bool line(char *body, size_t cap, size_t *len, const char *fmt, ...) {
 va_list args;
 va_start(args, fmt);
 const int n = vsnprintf(body + *len, cap - *len, fmt, args);
 va_end(args);
 if((size_t)n >= cap - *len) return false;
 *len += (size_t)n;
 return true;
}
bool metrics_write(char *body, size_t cap, size_t *len) {
 if(!line(body, cap, len, "# TYPE auxline_source_resolves_total counter\n")) return false;
 for(size_t s = 0; s < _Countof(resolves); ++s)
  if(!line(body, cap, len,
           "auxline_source_resolves_total{source=\"%s\",result=\"ok\"} %" PRIu64 "\n"
           "auxline_source_resolves_total{source=\"%s\",result=\"failed\"} %" PRIu64 "\n",
           source_name(s), read_count(&resolves[s].ok), source_name(s), read_count(&resolves[s].failed)))
   return false;
 if(!line(body, cap, len, "# TYPE auxline_loads_total counter\n")) return false;
 for(size_t s = 0; s < _Countof(loads); ++s)
  for(size_t k = 0; k < _Countof(outcomes); ++k)
   if(!line(body, cap, len, "auxline_loads_total{source=\"%s\",result=\"%s\"} %" PRIu64 "\n", source_name(s), outcomes[k], read_count(&loads[s][k]))) return false;
 if(!line(body, cap, len, "# TYPE auxline_plays_total counter\n")) return false;
 for(size_t s = 0; s < _Countof(plays); ++s)
  if(!line(body, cap, len, "auxline_plays_total{source=\"%s\"} %" PRIu64 "\n", source_name(s), read_count(&plays[s]))) return false;
 if(!line(body, cap, len, "# TYPE auxline_track_ends_total counter\n")) return false;
 for(size_t i = 0; i < _Countof(ends); ++i)
  if(!line(body, cap, len, "auxline_track_ends_total{reason=\"%s\"} %" PRIu64 "\n", reasons[i], read_count(&ends[i]))) return false;
 if(!line(body, cap, len, "# TYPE auxline_playback_faults_total counter\n")) return false;
 for(size_t i = 0; i < _Countof(faults); ++i)
  if(!line(body, cap, len, "auxline_playback_faults_total{stage=\"%s\"} %" PRIu64 "\n", stages[i], read_count(&faults[i]))) return false;
 if(!line(body, cap, len,
          "# TYPE auxline_voice_drops_total counter\nauxline_voice_drops_total %" PRIu64 "\n"
          "# TYPE auxline_duration_seconds histogram\n",
          read_count(&drops)))
  return false;
 for(size_t p = 0; p < _Countof(spans); ++p) {
  uint64_t count = 0;
  for(size_t b = 0; b < _Countof(edges); ++b) {
   count += read_count(&spans[p].bins[b]);
   if(!line(body, cap, len, "auxline_duration_seconds_bucket{phase=\"%s\",le=\"%.3f\"} %" PRIu64 "\n", phases[p], (double)edges[b] / 1000.0, count)) return false;
  }
  count += read_count(&spans[p].bins[_Countof(edges)]);
  const uint64_t ms = read_count(&spans[p].sum);
  if(!line(body, cap, len,
           "auxline_duration_seconds_bucket{phase=\"%s\",le=\"+Inf\"} %" PRIu64 "\n"
           "auxline_duration_seconds_count{phase=\"%s\"} %" PRIu64 "\n"
           "auxline_duration_seconds_sum{phase=\"%s\"} %" PRIu64 ".%03" PRIu64 "\n",
           phases[p], count, phases[p], count, phases[p], ms / 1000U, ms % 1000U))
   return false;
 }
 return true;
}
