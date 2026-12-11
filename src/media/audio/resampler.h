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
typedef struct MediaResampler MediaResampler;
mediastatus resampler_create(unsigned rate, MediaResampler **resampler);
void resampler_free(MediaResampler *resampler);
mediastatus get_window(const MediaResampler *resampler, uint64_t source_samples, uint64_t output_start, unsigned count, resampler_window *window);
bool resampler_render(const MediaResampler *resampler, const float *samples, size_t sample_count, resampler_window range, uint64_t source_samples, unsigned channels,
                      uint64_t output_start, unsigned count, float *output, size_t output_count);
