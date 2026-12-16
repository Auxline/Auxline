// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include <stdckdint.h>
#include <time.h>
static inline bool mono_now_ns(uint64_t *value) {
 struct timespec now;
 uint64_t now_ns;
 if(clock_gettime(CLOCK_MONOTONIC, &now) || now.tv_sec < 0 || now.tv_nsec < 0) return false;
 if(ckd_mul(&now_ns, (uint64_t)now.tv_sec, UINT64_C(1'000'000'000)) || ckd_add(&now_ns, now_ns, (uint64_t)now.tv_nsec)) now_ns = UINT64_MAX;
 *value = now_ns;
 return true;
}
static inline bool mono_ms(uint64_t *out) {
 struct timespec ts;
 if(clock_gettime(CLOCK_MONOTONIC, &ts) || ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1'000'000'000) return false;
 uint64_t ms;
 if(ckd_mul(&ms, (uint64_t)ts.tv_sec, 1000)) return false;
 if(ckd_add(out, ms, (uint64_t)ts.tv_nsec / 1'000'000U)) *out = UINT64_MAX;
 return true;
}
static inline void timespec_add_ms(struct timespec *time, uint64_t ms) {
 const long ns = time->tv_nsec + (long)(ms % 1000U) * 1'000'000L;
 time->tv_sec += (time_t)(ms / 1000U) + ns / 1'000'000'000L;
 time->tv_nsec = ns % 1'000'000'000L;
}
static inline int64_t wall_ms(void) {
 struct timespec now;
 if(timespec_get(&now, TIME_UTC) != TIME_UTC || now.tv_sec < 0 || now.tv_nsec < 0 || now.tv_nsec >= 1'000'000'000) return 0;
 const uint64_t seconds = (uint64_t)now.tv_sec;
 if(seconds > (uint64_t)INT64_MAX / 1000U) return INT64_MAX;
 const uint64_t ms = seconds * 1000U + (uint64_t)now.tv_nsec / 1'000'000U;
 return ms > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)ms;
}
