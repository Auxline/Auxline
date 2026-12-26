// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "text.h"
#include <stdint.h>
typedef struct trackopt {
 strview id, name;
 bool main, dubbed;
} trackopt;
typedef struct trackref {
 strview title, author, ident, srcname, uri, arturl, isrc;
 int64_t lenms, posms;
 bool seekable;
 const trackopt *dubs;
 size_t dubcount;
} trackref;
