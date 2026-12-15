// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
typedef struct {
 uint16_t last;
 bool initialized;
} seq_tracker;
void seq_reset(seq_tracker *tracker);
bool seq_observe(seq_tracker *tracker, uint16_t sequence, bool *gap);
int sequence_ack(const seq_tracker *tracker);
