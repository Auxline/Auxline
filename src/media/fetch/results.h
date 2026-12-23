// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media.h"
typedef enum loadkind { loadempty, loadtrack, loadsearch, loadlist } loadkind;
typedef struct listinfo {
 const char *kind;
 bool hastotal, haslen;
 strview name, identifier, uri, artworkurl, author, authorurl, sourcename;
 uint64_t totaltracks, known_ms;
} listinfo;
typedef struct results {
 loadkind type;
 bool partial;
 int32_t selected;
 trackref *tracks;
 size_t count, cap;
 listinfo list;
 struct block *blocks;
} results;
[[nodiscard]] results *resultsnew(loadkind type);
bool setlist(results *r, const listinfo *list);
bool addtrack(results *r, const trackref *track);
bool hasid(const results *r, strview id);
void resultsfree(results *r);
