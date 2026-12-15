// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
typedef enum loglevel : uint8_t { log_debug = 0, log_info, log_warn, log_error } loglevel;
void log_set_level(loglevel level);
bool log_enabled(loglevel level);
int64_t log_clock_us(void);
typedef struct logtime { char text[24]; } logtime;
logtime log_ms(int64_t ms);
logtime log_elapsed(int64_t started_us);
[[gnu::format(printf, 3, 4)]] void log_line(loglevel level, const char *category, const char *format, ...);
