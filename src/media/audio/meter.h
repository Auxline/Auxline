// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "audio.h"
#include "../media.h"
typedef struct meter {
 struct meter_window {
  size_t sample_count;
  double sum_squares[2];
  double sample_peak[2];
  double envelope[2][envelope_bins];
  double goertzel_first[2][meter_bands];
  double goertzel_second[2][meter_bands];
 } window;
 metersnap done_snapshot;
 bool completed;
 bool enabled;
} meter;
void meter_enable(meter *observer, bool enabled);
void meter_reset(meter *observer);
void meter_push(meter *observer, const float *interleaved);
[[nodiscard]] const metersnap *meter_take(meter *observer);
