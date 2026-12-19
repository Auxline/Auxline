// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../json.h"
#include "sources.h"
#include "fetch.h"
media_result sc_fetch_tracks(const uint64_t *ids, size_t count, fetch_session *session, cancel_check is_cancelled, void *cancel_context, yyjson_doc **out, media_error_view *error);
bool sc_playable(yyjson_val *policy);
media_result sc_media(sources_host *host, strview id, uint32_t, strview, media_error_view *error);
