// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "../../media/fetch/results.h"
#include "fetch.h"
#include <stddef.h>
media_result sc_parse_html(HttpReply *body, strview permalink, cancel_check is_cancelled, void *cancel_context, results_builder **out, media_error_view *error);
