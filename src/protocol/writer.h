// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../trackref.h"
#include <inttypes.h>
typedef struct json {
 char *data;
 size_t size, cap;
} json;
static inline strview jsonview(const json *b) { return (strview){b->data, b->size}; }
static inline const char *yes(bool value) { return value ? "true" : "false"; }
void raw(json *b, strview text);
void quote(json *b, strview text);
void pair(json *b, const char *key, strview value);
[[gnu::format(printf, 2, 3)]] void add(json *b, const char *format, ...);
void trackenc(json *b, const trackref *track);
void puttrack(json *b, const trackref *track, strview encoded, bool options, strview userdata);
[[nodiscard]] trackref *trackdec(strview encoded);
