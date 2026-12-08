// SPDX-License-Identifier: Apache-2.0
#include "log.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
static atomic_uchar minimum_level = log_info;
void log_set_level(loglevel level) { atomic_store(&minimum_level, level); }
bool log_enabled(loglevel level) { return level >= atomic_load(&minimum_level); }
int64_t log_clock_us(void) {
 struct timespec now;
 if(clock_gettime(CLOCK_MONOTONIC, &now)) return 0;
 return (int64_t)now.tv_sec * 1'000'000 + now.tv_nsec / 1000;
}
logtime log_ms(int64_t ms) {
 logtime out;
 if(ms < 1000) snprintf(out.text, sizeof(out.text), "%" PRId64 "ms", ms);
 else {
  const int64_t tenths = ms / 100 + (ms % 100 >= 50);
  snprintf(out.text, sizeof(out.text), "%" PRId64 ".%" PRId64 "s", tenths / 10, tenths % 10);
 }
 return out;
}
logtime log_elapsed(int64_t started_us) {
 const int64_t elapsed = log_clock_us() - started_us;
 if(elapsed >= 1000) return log_ms(elapsed / 1000);
 logtime out;
 snprintf(out.text, sizeof(out.text), "%" PRId64 "\xc2\xb5s", elapsed);
 return out;
}
void log_line(loglevel level, const char *category, const char *format, ...) {
 static const char *const marks[] = {
 [log_debug] = "\x1b[38;2;120;133;150m\xc2\xb7",
 [log_info] = "\x1b[32m\xe2\xa6\x81",
 [log_warn] = "\x1b[33m\xe2\x96\xb2",
 [log_error] = "\x1b[31m\xc3\x97",
 };
 if(!log_enabled(level)) return;
 const time_t now = time(nullptr);
 struct tm local;
 if(!localtime_r(&now, &local)) return;
 char line[2048];
 int size = snprintf(line, sizeof(line), " \x1b[90m%02d:%02d:%02d\x1b[0m  %s\x1b[0m  \x1b[%sm%-7s\x1b[0m  %s", local.tm_hour, local.tm_min, local.tm_sec, marks[level],
                     level == log_debug ? "38;2;120;133;150" : "37", category, level == log_debug ? "\x1b[38;2;120;133;150m" : "");
 if(size <= 0 || (size_t)size >= sizeof(line)) return;
 va_list arguments;
 va_start(arguments, format);
 const int message = vsnprintf(line + size, sizeof(line) - (size_t)size, format, arguments);
 va_end(arguments);
 if(message < 0) return;
 size = (size_t)size + (size_t)message >= sizeof(line) - 6U ? (int)sizeof(line) - 6 : size + message;
 size += snprintf(line + size, sizeof(line) - (size_t)size, "\x1b[0m\n");
 fwrite(line, 1, (size_t)size, stdout);
 fflush(stdout);
}
