// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../media/fetch/results.h"
#include "sources.h"
#include "fetch.h"
bool bc_host_matches(strview host);
media_result bc_load(strview id, bool search, cancel_check cancelled, void *context, results_builder **out, media_error_view *error);
media_result bc_media(strview id, cancel_check cancelled, void *context, media_sink sink, void *sink_context, media_error_view *error);
