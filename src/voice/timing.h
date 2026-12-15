// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
static constexpr int64_t frame_spacing_ns = INT64_C(20'000'000);
static inline int64_t time_add_sat(int64_t base, int64_t duration) {
 if(duration <= 0) return base;
 return base > INT64_MAX - duration ? INT64_MAX : base + duration;
}
static inline int64_t media_phase_ns(int64_t at_ns) {
 const int64_t remainder = at_ns % INT64_C(2'000'000);
 return remainder == 0 ? at_ns : time_add_sat(at_ns, INT64_C(2'000'000) - remainder);
}
static inline int64_t time_diff_sat(int64_t later, int64_t earlier) {
 if(later <= earlier) return 0;
 if(earlier < 0 && later > INT64_MAX + earlier) return INT64_MAX;
 return later - earlier;
}
