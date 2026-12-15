// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../voice.h"
#include "../timing.h"
typedef struct stutter_state {
 int64_t sent_ns, position_ms, gap_ns;
 stutterlog active, pending;
} stutter_state;
static inline void stutter_close(stutter_state *state) {
 if(!state->active.count) return;
 if(!state->pending.count) state->pending = state->active;
 else {
  state->pending.count += state->active.count;
  state->pending.end_ms = state->active.end_ms;
  if(state->active.max_ms > state->pending.max_ms) state->pending.max_ms = state->active.max_ms;
 }
 state->active.count = 0;
}
static inline stutterlog stutter_take(stutter_state *state) {
 const stutterlog report = state->pending;
 state->pending.count = 0;
 return report;
}
static inline void stutter_reset(stutter_state *state) {
 stutter_close(state);
 state->sent_ns = 0;
}
static inline void stutter_sent(stutter_state *state, int64_t now_ns, int64_t position_ms) {
 if(now_ns <= 0) return;
 if(state->sent_ns && now_ns >= state->sent_ns) {
  const int64_t late_ns = now_ns - state->sent_ns - frame_spacing_ns;
  if(late_ns >= 100'000'000) {
   const int64_t late_ms = late_ns / 1'000'000;
   if(!state->active.count) state->active = (stutterlog){.position_ms = state->position_ms, .max_ms = late_ms};
   if(late_ms > state->active.max_ms) state->active.max_ms = late_ms;
   state->active.end_ms = state->position_ms;
   ++state->active.count;
   state->gap_ns = now_ns;
  } else if(state->active.count && now_ns - state->gap_ns >= 2'000'000'000) stutter_close(state);
 }
 state->sent_ns = now_ns;
 state->position_ms = position_ms;
}
