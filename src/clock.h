// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include <time.h>
static inline int64_t mono_ns(void) {
 struct timespec now;
 clock_gettime(CLOCK_MONOTONIC, &now);
 return (int64_t)now.tv_sec * 1'000'000'000 + now.tv_nsec;
}
static inline int64_t mono_ms(void) { return mono_ns() / 1'000'000; }
static inline int64_t wall_ms(void) {
 struct timespec now;
 timespec_get(&now, TIME_UTC);
 return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1'000'000;
}
