// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../media/fetch/results.h"
#include "sources.h"
#include "fetch.h"
#include "internal/error.h"
#include "json.h"
#include <string.h>
#include <yyjson.h>
media_result public_json(strview url, strview host, strview payload, cancel_check cancelled, void *context, fetch_session *session, yyjson_doc **doc, media_error_view *error);
media_result public_add_valid(results_builder *builder, strview source, strview id, strview uri, strview title, strview author, int64_t duration, strview artwork, strview isrc);
media_result public_add_track(results_builder *builder, strview source, strview id, strview uri, strview title, strview author, int64_t duration, strview artwork, strview isrc);
bool public_set_list(results_builder *builder, strview source, strview id, strview uri, strview title, strview author, strview artwork, uint32_t kind, uint64_t total);
media_result publish_mp3(strview source, strview url, media_sink sink, void *sink_context, media_error_view *error);
