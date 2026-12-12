// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../fetch.h"
#include "parser.h"
media_result deezer_client_load(strview identifier, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error);
media_result deezer_client_search(strview query, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error);
