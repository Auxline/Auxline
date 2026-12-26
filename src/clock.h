// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
#include <time.h>
static inline int64_t monons(void) {
 struct timespec now;
 clock_gettime(CLOCK_MONOTONIC, &now);
 return (int64_t)now.tv_sec * 1'000'000'000 + now.tv_nsec;
}
static inline int64_t monoms(void) { return monons() / 1'000'000; }
static inline int64_t wallms(void) {
 struct timespec now;
 timespec_get(&now, TIME_UTC);
 return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1'000'000;
}
