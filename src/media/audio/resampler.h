// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../audio.h"
#include "../codec/media-io.h"
#include <stddef.h>
#include <stdint.h>
static constexpr unsigned resampler_taps = 64;
static constexpr int resampler_radius = 32;
typedef struct resampler_window {
 uint64_t first;
 uint64_t last;
} resampler_window;
typedef struct resamp resamp;
mediastatus resampler_create(unsigned rate, resamp **resampler);
void resampler_free(resamp *resampler);
mediastatus get_window(const resamp *resampler, uint64_t source_samples, uint64_t output_start, unsigned count, resampler_window *window);
void resampler_render(const resamp *resampler, const float *samples, resampler_window range, uint64_t source_samples, unsigned channels, uint64_t output_start, unsigned count,
                      float *output);
