// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <stdint.h>
typedef enum loglevel : uint8_t { logdebug, loginfo, logwarn, logerror } loglevel;
typedef struct logtime { char text[24]; } logtime;
extern loglevel logleast;
logtime log_ms(int64_t ms);
[[gnu::format(printf, 3, 4)]] void logline(loglevel level, const char *category, const char *format, ...);
