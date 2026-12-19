// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
static constexpr int64_t frame_spacing_ns = INT64_C(20'000'000);
static inline int64_t media_phase_ns(int64_t at_ns) {
 const int64_t remainder = at_ns % INT64_C(2'000'000);
 return remainder == 0 ? at_ns : at_ns + INT64_C(2'000'000) - remainder;
}
static inline int64_t time_diff_sat(int64_t later, int64_t earlier) { return later > earlier ? later - earlier : 0; }
