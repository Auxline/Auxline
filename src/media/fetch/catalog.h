// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "results.h"
#include "sources.h"
bool cataloginit(const struct config *cfg, const char **error);
size_t catalognames(strview *names);
bool cataloghit(strview id, const srcentry **out);
mediastatus catalogload(const srcentry *source, strview id, stopflag *cancel, results **out, const char **why);
const trackref *bestmatch(const trackref *target, const results *found, bool exact);
