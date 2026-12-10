// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "media-io.h"
#include <stddef.h>
#include <stdint.h>
typedef struct observed_cue {
 uint64_t time_ns;
 uint64_t position;
} observed_cue;
static constexpr size_t webm_max_cues = 100'000;
typedef struct cue_index {
 observed_cue *entries;
 size_t size, capacity;
 observed_cue last;
 bool has_last;
} cue_index;
mediastatus cue_insert(cue_index *index, uint64_t time_ns, uint64_t position);
bool cue_anchor(const cue_index *index, uint64_t time_ns, observed_cue *cue);
