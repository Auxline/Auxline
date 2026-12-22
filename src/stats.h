// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
typedef struct statssnap {
 int64_t uptime_ms;
 uint64_t free, used, allocated, reservable;
 int cores;
 double sysload, cpuload;
} statssnap;
statssnap statssample(void);
