// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../media/fetch/results.h"
bool spotify_id_valid(strview identifier);
media_result embed_results(strview response, strview identifier, const char *kind, results_builder **out, media_error_view *error);
