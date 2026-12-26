// SPDX-License-Identifier: Apache-2.0
#include "log.h"
#include "clock.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define grey "\x1b[38;2;120;133;150m"
loglevel logleast= loginfo;
logtime logms(int64_t ms) {
 logtime out;
 if(ms < 1000) snprintf(out.text, sizeof(out.text), "%" PRId64 "ms", ms);
 else snprintf(out.text, sizeof(out.text), "%.1fs", (double)ms / 1000);
 return out;
}
void logline(loglevel level, const char *category, const char *format, ...) {
 static const char *const marks[]= {grey "·", "\x1b[32m⦁", "\x1b[33m▲", "\x1b[31m×"};
 if(level < logleast) return;
 static const char *const names[][2]= {{"soundcloud", "scloud"}, {"applemusic", "apple"}, {"amazonmusic", "amazon"}};
 for(size_t i= 0; i < _Countof(names); ++i)
  if(!strcmp(category, names[i][0])) category= names[i][1];
 const time_t now= wallms() / 1000;
 struct tm t;
 localtime_r(&now, &t);
 char line[2048];
 const int size= snprintf(line, sizeof(line), " \x1b[90m%02d:%02d:%02d\x1b[0m  %s\x1b[0m  %s%-7s\x1b[0m  %s", t.tm_hour, t.tm_min, t.tm_sec, marks[level],
                          level == logdebug ? grey : "\x1b[37m", category, level == logdebug ? grey : "");
 va_list args;
 va_start(args, format);
 const int body= vsnprintf(line + size, sizeof(line) - (size_t)size, format, args);
 va_end(args);
 size_t n= (size_t)size + (size_t)body;
 if(n > sizeof(line) - 5) n= sizeof(line) - 5;
 memcpy(line + n, "\x1b[0m\n", 5);
 write(1, line, n + 5);
}
