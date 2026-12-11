// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stddef.h>
typedef struct MediaTimescale MediaTimescale;
[[nodiscard]] MediaTimescale *ts_create(void);
void ts_configure(MediaTimescale *timescale, double resample_step, double tempo);
void ts_reset(MediaTimescale *timescale);
size_t timescale_push(MediaTimescale *timescale, const float *frames, size_t count);
void ts_flush(MediaTimescale *timescale);
bool ts_drained(const MediaTimescale *timescale);
size_t timescale_pull(MediaTimescale *timescale, float *frames, size_t count);
