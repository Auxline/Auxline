// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "results.h"
#include "sources.h"
#include <stdatomic.h>
#include <string.h>
struct media_catalog {
 bool enabled[sources_len];
 struct {
  atomic_uint_fast64_t ok;
  atomic_uint_fast64_t failed;
 } resolves[sources_len + 1U];
};
const trackref *catalog_best_match(const trackref *target, const load_result_view *matches);
