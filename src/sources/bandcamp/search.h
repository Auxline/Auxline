// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "client.h"
#include <yyjson.h>
typedef struct bc_search_item {
 strview canonical;
 uint64_t band_id, track_id;
 strview title, author;
 int64_t duration;
 uint64_t artwork_id;
 media_result status;
 media_error_view error;
} bc_search_item;
bool bc_url(strview input, strview *host, strview *url, bool *album);
media_result bc_details(uint64_t band, uint64_t track, fetch_session *session, cancel_check cancelled, void *context, yyjson_doc **doc, media_error_view *error);
bool bc_search_parse(bc_search_item *item, const yyjson_doc *doc);
media_result bc_search_append(results_builder *builder, const bc_search_item *item);
media_result bc_results(results_builder *builder, yyjson_doc *doc, cancel_check cancelled, void *context, media_error_view *error);
media_result bc_search_page(strview id, cancel_check cancelled, void *context, yyjson_doc **doc, media_error_view *error);
