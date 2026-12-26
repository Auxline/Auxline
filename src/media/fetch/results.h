// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media.h"
typedef enum loadkind { loadempty, loadtrack, loadfind, loadlist } loadkind;
typedef struct listinfo {
 const char *kind;
 bool hastotal, haslen;
 strview name, ident, uri, arturl, author, authorurl, srcname;
 uint64_t alltracks, knownms;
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
[[nodiscard]] results *resnew(loadkind type);
void setlist(results *r, const listinfo *list);
void addtrack(results *r, const trackref *track);
bool hasid(const results *r, strview id);
void resfree(results *r);
