// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "json.h"
#include "../media/fetch/results.h"
#include "sources.h"
#include "fetch.h"
media_result provider_search(strview source, strview query, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error);
