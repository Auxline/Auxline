// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media.h"
typedef struct results_builder results_builder;
[[nodiscard]] results_builder *results_create(load_kind type);
media_result results_single(results_builder **out, const trackref *track, media_error_view *error);
bool results_set_collection(results_builder *result, strview name, const collection_view *collection);
bool results_add_track(results_builder *result, const trackref *track);
size_t results_count(const results_builder *result);
bool results_has_id(const results_builder *result, strview id);
void results_set_partial(results_builder *result, bool partial);
void results_select(results_builder *result, int32_t selected);
static inline media_result results_finish(results_builder **out, results_builder *builder, media_result status) {
 if(status == result_ok) *out = builder;
 else results_free(builder);
 return status;
}
