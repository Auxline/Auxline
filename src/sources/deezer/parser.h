// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../media/fetch/results.h"
#include <stddef.h>
typedef struct deezer_result {
 results_builder *builder;
 size_t offset;
 uint64_t total_tracks;
 char *artwork;
 size_t artwork_size;
 bool more;
} deezer_result;
media_result deezer_track_results(strview body, strview identifier, results_builder **out, media_error_view *error);
media_result deezer_search_results(strview body, results_builder **out, media_error_view *error);
media_result deezer_parse_list(strview body, strview resource_kind, strview identifier, deezer_result *result, media_error_view *error);
media_result deezer_list_page(strview body, deezer_result *result, media_error_view *error);
