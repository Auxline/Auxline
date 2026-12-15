// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../protocol/responses.h"
#include <yyjson.h>
typedef struct lyricsline {
 int64_t time;
 union {
  strview text;
  struct {
   size_t offset;
   size_t size;
  } json;
 };
} lyricsline;
typedef struct lyrics_data {
 jsonreply body;
 lyricsline *lines;
 size_t count;
} lyrics_data;
void lyrics_data_free(lyrics_data *data);
unsigned int lyrics_format(yyjson_val *root, int64_t duration, lyrics_data *out, bool index);
