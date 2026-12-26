// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "results.h"
#include "sources.h"
bool catinit(const struct config *cfg, const char **error);
size_t catnames(strview *names);
bool cathit(strview id, const srcentry **out);
mstatus catload(const srcentry *source, strview id, stopflag *cancel, results **out, const char **why);
const trackref *bestmatch(const trackref *target, const results *found, bool exact);
