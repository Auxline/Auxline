// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "parsing.h"
#include "fetch.h"
media_result spotify_client_load(strview identifier, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error);
