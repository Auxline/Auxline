// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
#include <stdint.h>
typedef struct trackopt {
 strview id, name;
 bool main, dubbed;
} trackopt;
typedef struct trackref {
 strview title, author, identifier, sourcename, uri, artworkurl, isrc;
 int64_t length_ms, position_ms;
 bool stream, seekable, surelen;
 const trackopt *audiotracks;
 size_t trackcount;
} trackref;
