// SPDX-License-Identifier: Apache-2.0
#include "sequence.h"
void seq_reset(seq_tracker *tracker) { *tracker = (seq_tracker){}; }
bool seq_observe(seq_tracker *tracker, uint16_t sequence, bool *gap) {
 *gap = false;
 if(!tracker->initialized) {
  tracker->last = sequence;
  tracker->initialized = true;
  return true;
 }
 const uint16_t delta = (uint16_t)(sequence - tracker->last);
 if(!delta || delta >= UINT16_C(0x8000)) return false;
 *gap = delta > 1;
 tracker->last = sequence;
 return true;
}
int sequence_ack(const seq_tracker *tracker) { return tracker->initialized ? (int)tracker->last : -1; }
