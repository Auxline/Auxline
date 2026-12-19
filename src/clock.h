// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include <time.h>
static inline uint64_t mono_now_ns(void) {
 struct timespec now;
 clock_gettime(CLOCK_MONOTONIC, &now);
 return (uint64_t)now.tv_sec * 1'000'000'000U + (uint64_t)now.tv_nsec;
}
static inline uint64_t mono_ms(void) { return mono_now_ns() / 1'000'000U; }
static inline void timespec_add_ms(struct timespec *time, uint64_t ms) {
 const long ns = time->tv_nsec + (long)(ms % 1000U) * 1'000'000L;
 time->tv_sec += (time_t)(ms / 1000U) + ns / 1'000'000'000L;
 time->tv_nsec = ns % 1'000'000'000L;
}
static inline int64_t wall_ms(void) {
 struct timespec now;
 timespec_get(&now, TIME_UTC);
 return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1'000'000;
}
