// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
typedef struct statssnap {
 int64_t upms;
 uint64_t free, used, allocated, resv;
 int cores;
 double sysload, cpuload;
} statssnap;
statssnap statstick(void);
