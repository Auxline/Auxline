// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../media/fetch/results.h"
#include "sources.h"
#include "fetch.h"
media_result audius_load(strview id, bool search, cancel_check cancelled, void *context, results_builder **out, media_error_view *error);
media_result audius_media(sources_host *host, strview id, uint32_t, strview, media_error_view *error);
