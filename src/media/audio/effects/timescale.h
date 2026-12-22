// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
typedef struct stretcher stretcher;
[[nodiscard]] stretcher *ts_create(void);
void ts_configure(stretcher *timescale, double resample_step, double tempo);
void ts_reset(stretcher *timescale);
size_t timescale_push(stretcher *timescale, const float *frames, size_t count);
void ts_flush(stretcher *timescale);
bool ts_drained(const stretcher *timescale);
size_t timescale_pull(stretcher *timescale, float *frames, size_t count);
