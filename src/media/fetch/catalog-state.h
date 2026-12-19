// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "results.h"
#include "sources.h"
#include <string.h>
struct media_catalog { bool enabled[sources_len]; };
const trackref *catalog_best_match(const trackref *target, const load_result_view *matches);
media_result catalog_match(const media_catalog *catalog, strview identifier, const sources_entry **out);
media_result catalog_load(const sources_entry *source, strview identifier, cancel_token *cancel, media_load_result **out, media_error_view *error);
